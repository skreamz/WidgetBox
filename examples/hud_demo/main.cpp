// HUD demo (Layer 3a): a game-style HUD showing the animation work. A health ValueBar (a gain
// bar and a lagging bar behind it) and a score Counter react to the Damage, Heal and Score
// buttons; an icon spins under the animate() builder; Pause opens a Dialog, which pops in and fades
// out by the theme's on-appear and on-disappear triggers (Dialog.pause). The menu's slide-in, the
// buttons' hover wiggle and the dialog's pop-in and fade-out are @animation blocks in hud.wbtheme.
//
// hud.wbtheme lives next to this file (WB_HUD_THEME_DIR, or the WIDGETBOX_THEME_DIR environment
// variable). Edit it while the example runs: the change shows within half a second.
//
// The World tab (Layer 3f) is the world UI: a top-down "world" of 6 targets moving on circles
// under a perspective camera that orbits the centre (about 40 lines of math below, no engine). A
// WorldAnchorLayer names the targets (two of the names turn into edge arrows when their target
// leaves the view), Space (or the Spawn button) throws a damage number at a random target, a
// Minimap with a generated 128 x 128 grid texture and a Compass follow the camera, and a
// WorldScreen "terminal" with two Buttons is shown as a plate. wb::App's owning renderer ignores
// setTarget and has no render-to-texture hook, so the plate is a texture drawn by the host (a
// grid of the screen's two buttons) and not the screen's own window: a borrowing SDL3 renderer
// or the Vulkan renderer can render a window into a texture (examples/embedded,
// examples/vulkan_embedded). The plate
// forwards clicks as uv to the screen (WorldScreen::pointerMove, pointerDown and pointerUp),
// which is the host's own hit test for ray input.
//
// The smoke test (WIDGETBOX_APP_HEADLESS) presses Damage once and, after its frames, checks that
// the HUD animated: it returns 1 (hud-check-failed) unless the value is 83, the fill has moved
// off 100 towards it, the lagging bar has not fallen behind the fill, and the icon has turned.
// It then opens and closes the pause dialog: closed, it is no longer open at once, and it is
// painted (exiting) until its fade-out ends.
// It also checks the world: 6 anchors, a spawned damage number alive, a compass marker on the
// same side of the centre as its target in the 3D view, and a pointer click queued on the main
// window over the plate (so TerminalPlate's uv mapping runs) that reached the terminal screen's
// first button; then it logs hud-world-ready, and hud-demo-exit once the screen and the app
// have been destroyed.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>

#include <widgetbox/animation.hpp>
#include <widgetbox/app.hpp>
#include <widgetbox/dialog.hpp>
#include <widgetbox/easing.hpp>
#include <widgetbox/hud.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/tab_bar.hpp>
#include <widgetbox/widgets.hpp>
#include <widgetbox/world_screen.hpp>

namespace {

constexpr std::size_t kTargets = 6;

// The camera: it orbits the world's centre at `radius` and `height`, looking at the centre.
// The world is x, y on the ground and z up. Written for the example; a game uses its own.
struct Camera {
    float angle = 0;  // radians
    float radius = 14, height = 8;
    float tanHalfFov = 0.55f;
    wb::Vec3 eye() const { return {radius * std::cos(angle), radius * std::sin(angle), height}; }
};

// The viewport fraction of `p` inside the view rect `view` of a window of `win` layout units. A
// point behind the camera keeps its side (|zc|) and says so through `behind`.
std::optional<wb::Projection> project(const Camera& cam, wb::Vec3 p, wb::Rect view, wb::Size win) {
    if (win.w <= 0 || win.h <= 0 || view.w <= 0 || view.h <= 0) return std::nullopt;
    const wb::Vec3 e = cam.eye();
    auto norm = [](wb::Vec3 v) {
        const float n = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        return n > 0 ? wb::Vec3{v.x / n, v.y / n, v.z / n} : v;
    };
    auto dot = [](wb::Vec3 a, wb::Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    auto cross = [](wb::Vec3 a, wb::Vec3 b) {
        return wb::Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const wb::Vec3 fwd = norm({-e.x, -e.y, -e.z});
    const wb::Vec3 right = norm(cross(fwd, {0, 0, 1}));
    const wb::Vec3 up = cross(right, fwd);
    const wb::Vec3 d{p.x - e.x, p.y - e.y, p.z - e.z};
    const float xc = dot(d, right), yc = dot(d, up), zc = dot(d, fwd);
    const float w = (std::max)(std::fabs(zc), 0.001f);
    const float aspect = view.w / view.h;
    const float u = xc / (w * cam.tanHalfFov * aspect) * 0.5f + 0.5f;
    const float v = 0.5f - yc / (w * cam.tanHalfFov) * 0.5f;
    return wb::Projection{{(view.x + u * view.w) / win.w, (view.y + v * view.h) / win.h},
                          zc <= 0.001f, std::sqrt(dot(d, d))};
}

// Target i on its circle at time t.
wb::Vec3 targetAt(std::size_t i, float t) {
    const float r = 2.f + 2.2f * static_cast<float>(i);
    const float speed = (i % 2 == 0 ? 0.35f : -0.5f) / (1.f + 0.15f * static_cast<float>(i));
    const float a = static_cast<float>(i) * 1.1f + speed * t;
    return {r * std::cos(a), r * std::sin(a), 0};
}

// 128 x 128 RGBA8: a dark green map with a grid every 16 texels and brighter centre axes.
std::vector<std::byte> mapPixels() {
    std::vector<std::byte> px(128 * 128 * 4);
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) {
            std::uint8_t g = 60;
            if (x % 16 == 0 || y % 16 == 0) g = 110;
            if (x == 64 || y == 64) g = 190;
            std::byte* q = &px[static_cast<std::size_t>(y * 128 + x) * 4];
            q[0] = std::byte{10};
            q[1] = static_cast<std::byte>(g);
            q[2] = std::byte{40};
            q[3] = std::byte{255};
        }
    return px;
}

// The terminal screen's logical layout (units): two buttons, and the plate texture is the same
// size in texels, so a unit is a texel.
constexpr wb::Size kScreen{160, 100};
constexpr std::array<wb::Rect, 2> kScreenButtons{wb::Rect{10, 40, 60, 30}, wb::Rect{90, 40, 60, 30}};

// The plate the host shows for the terminal: 160 x 100 RGBA8, a dark panel with a light box at
// each button.
std::vector<std::byte> platePixels() {
    std::vector<std::byte> px(160 * 100 * 4);
    for (int y = 0; y < 100; ++y)
        for (int x = 0; x < 160; ++x) {
            bool inButton = false;
            for (const wb::Rect& b : kScreenButtons)
                inButton = inButton || b.contains({static_cast<float>(x), static_cast<float>(y)});
            const std::uint8_t c = inButton ? 150 : 30;
            std::byte* q = &px[static_cast<std::size_t>(y * 160 + x) * 4];
            q[0] = static_cast<std::byte>(c);
            q[1] = static_cast<std::byte>(inButton ? 190 : 40);
            q[2] = static_cast<std::byte>(inButton ? 230 : 55);
            q[3] = std::byte{255};
        }
    return px;
}

// Shows the terminal's plate and forwards the pointer to the screen as uv: the host's own hit
// test (here a rect; a game casts a ray against its mesh).
class TerminalPlate final : public wb::Widget {
public:
    TerminalPlate(wb::TextureId plate, wb::WorldScreen& screen) : plate_(plate), screen_(screen) {
        layout().preferred = wb::Size{240, 150};
    }
    wb::Size measure(wb::Size) override { return {240, 150}; }
    bool handleEvent(const wb::Event& e) override {
        const auto* pe = std::get_if<wb::PointerEvent>(&e);
        if (!pe) return false;
        const wb::Rect b = bounds();
        const wb::Vec2 uv{(pe->pos.x - b.x) / b.w, (pe->pos.y - b.y) / b.h};
        switch (pe->action) {
            case wb::PointerAction::Move: screen_.pointerMove(uv, pe->pointerId, pe->type); return true;
            case wb::PointerAction::Down:
                screen_.pointerMove(uv, pe->pointerId, pe->type);
                screen_.pointerDown(pe->button, pe->pointerId);
                return true;
            case wb::PointerAction::Up:
                screen_.pointerUp(pe->button, pe->pointerId);
                return true;
            case wb::PointerAction::Cancel:
            case wb::PointerAction::Leave: screen_.pointerMove(std::nullopt, pe->pointerId, pe->type); return true;
        }
        return false;
    }
    std::string_view typeName() const override { return "TerminalPlate"; }

protected:
    void paintContent(wb::Painter& p) override { p.image(plate_, bounds(), {0, 0, 1, 1}); }

private:
    wb::TextureId plate_;
    wb::WorldScreen& screen_;
};

// The "world": a ground drawn from the projector, the anchored names and the damage numbers.
class WorldView final : public wb::Canvas {
public:
    WorldView() {
        setHitTestVisible(true);
        // Focusable (Space spawns a damage number), so a screen reader needs a name and a role.
        setAccessibleName("World view");
        setAccessibleRole(wb::AccessRole::Group);
        names_ = &add<wb::WorldAnchorLayer>();
        names_->layout().anchors = {0, 0, 1, 1};
        numbers_ = &add<wb::TransientLayer>();
        numbers_->layout().anchors = {0, 0, 1, 1};
        kind_ = numbers_->addKind({.seconds = 1.1f, .velocity{0, -60}, .spread = 25, .color{255, 90, 70, 255}});
        for (std::size_t i = 0; i < kTargets; ++i) {
            wb::WorldAnchor a{.position = targetAt(i, 0), .pivot{0.5f, 1}, .offset{0, -6},
                              .offscreen = i >= 4 ? wb::Offscreen::Edge : wb::Offscreen::Hide,
                              .fadeNear = 14, .fadeFar = 30, .scaleNear = 12, .scaleFar = 28,
                              .minScale = 0.6f};
            a.position.z = 1.2f;
            auto& l = names_->addAnchored<wb::Label>(a, "T" + std::to_string(i + 1));
            l.setHitTestVisible(false);
            labels_[i] = &l;
        }
        const wb::WorldProjector projector = [this](wb::Vec3 p) { return projectNow(p); };
        names_->setProjector(projector);
        numbers_->setProjector(projector);
    }

    // The world ticks (and redraws every frame) only while its tab shows.
    void setActive(bool on) {
        active_ = on;
        if (on) startTicking();
    }
    std::optional<wb::Projection> projectPoint(wb::Vec3 p) const { return projectNow(p); }
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        const auto* k = std::get_if<wb::KeyEvent>(&e);
        if (!k || !k->down || k->repeat || k->key != wb::Key::Space) return false;
        spawnDamage();
        return true;
    }

    // Space: a damage number over a random target.
    void spawnDamage() {
        const std::size_t i = next() % kTargets;
        wb::Vec3 p = targetAt(i, time_);
        p.z = 1.6f;
        numbers_->spawnNumber(p, static_cast<std::int64_t>(10 + next() % 90), kind_);
    }

    // Moves the camera and the targets by dt and reprojects every world-anchored widget.
    void advance(float dt) {
        time_ += dt;
        cam_.angle = 0.2f * time_;
        for (std::size_t i = 0; i < kTargets; ++i) {
            wb::Vec3 p = targetAt(i, time_);
            p.z = 1.2f;
            names_->setAnchorPosition(*labels_[i], p);
        }
        names_->reproject();
        numbers_->reproject();
    }
    bool tick(float dt) override {
        advance(dt);
        if (onMoved) onMoved();
        return active_;
    }

    const Camera& camera() const { return cam_; }
    float time() const { return time_; }
    wb::WorldAnchorLayer& names() { return *names_; }
    wb::TransientLayer& numbers() { return *numbers_; }
    std::function<void()> onMoved;

protected:
    void paintContent(wb::Painter& p) override {
        const wb::Rect b = bounds();
        p.fillRect(b, {18, 24, 34, 255});
        // Each target's ground point as a dot that shrinks with distance, and the centre.
        const wb::Window* w = window();
        if (!w) return;
        auto dot = [&](wb::Vec3 world, float size, wb::Color c) {
            const auto pr = projectNow(world);
            if (!pr || pr->behind) return;
            const wb::Size win = w->layoutSize();
            const wb::Vec2 at{pr->viewport.x * win.w, pr->viewport.y * win.h};
            if (!b.contains(at)) return;
            const float s = size * 12.f / (std::max)(pr->distance, 6.f);
            p.fillCircle(at, s, c);
        };
        dot({0, 0, 0}, 8, {200, 200, 200, 255});
        for (std::size_t i = 0; i < kTargets; ++i) dot(targetAt(i, time_), 6, {90, 200, 255, 255});
    }

private:
    std::optional<wb::Projection> projectNow(wb::Vec3 p) const {
        const wb::Window* w = window();
        if (!w) return std::nullopt;
        return project(cam_, p, bounds(), w->layoutSize());
    }
    std::uint32_t next() {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return rng_;
    }

    wb::WorldAnchorLayer* names_ = nullptr;
    wb::TransientLayer* numbers_ = nullptr;
    wb::TransientKindId kind_{};
    std::array<wb::Label*, kTargets> labels_{};
    Camera cam_;
    float time_ = 0;
    bool active_ = false;
    std::uint32_t rng_ = 0x2545F491u;
};

std::string themeDir() {
    if (const char* dir = SDL_getenv("WIDGETBOX_THEME_DIR"); dir && *dir) return dir;
    return WB_HUD_THEME_DIR;
}

// The demo; its WorldScreen, then its App, are destroyed on return.
int runDemo() {
    wb::App app{"HUD demo", {720, 480}};
    wb::Context& ctx = app.context();
    // The smoke check is about animations running, so the host's Reduce Motion (on for some CI
    // runners, which the App follows) must not cut them short. Set before any animation starts:
    // turning reduced motion off affects only animations started afterwards (the icon's endless
    // spin would stay frozen).
    if (SDL_getenv("WIDGETBOX_APP_HEADLESS") && SDL_getenv("WIDGETBOX_APP_SMOKE_ITERATIONS"))
        ctx.setReducedMotionOverride(false);
    wb::ThemeFile& file = app.loadTheme(themeDir() + "/hud.wbtheme");
    ctx.setTheme(file.theme());

    // Two tabs over two pages: the HUD of Layer 3a and the world UI of Layer 3f.
    auto& shell = app.window().root().add<wb::Column>();
    auto& tabs = shell.add<wb::TabBar>();
    tabs.addTab({.text = "HUD"});
    tabs.addTab({.text = "World"});
    tabs.setCurrent(0);

    auto& page = shell.add<wb::Row>();
    page.layout().stretch = 1;
    page.setSpacing(24);
    page.setPadding(wb::Insets::all(24));

    // The menu: its on-appear animation staggers the four buttons in.
    auto& menu = page.add<wb::Column>();
    menu.setTag("menu");
    menu.setSpacing(8);
    for (const char* name : {"Play", "Options", "Credits", "Quit"}) {
        auto& b = menu.add<wb::Button>(name);
        if (std::string_view(name) == "Quit") b.onClick([&app] { app.quit(); });
    }

    auto& hud = page.add<wb::Column>();
    hud.layout().stretch = 1;
    hud.setSpacing(12);

    auto& top = hud.add<wb::Row>();
    top.setSpacing(12);
    auto& icon = top.add<wb::Panel>();
    icon.layout().preferred = wb::Size{32, 32};
    icon.layout().crossAlign = wb::Align::Center;
    top.add<wb::Label>("Health");
    auto& health = top.add<wb::ValueBar>();
    health.setRange(0, 100).setValueImmediate(100);
    health.layout().stretch = 1;
    health.layout().preferred.h = 20;
    health.layout().crossAlign = wb::Align::Center;
    top.add<wb::Label>("Score");
    auto& score = top.add<wb::Counter>();
    score.setGrouping(true).setReserveDigits(7);

    // The icon spins forever: duration and ease shape the track added after them. The builder
    // starts it when the statement ends.
    wb::animate(icon).duration(2).ease(wb::Ease::Linear).rotate(0, 360).repeat(-1);

    auto& buttons = hud.add<wb::Row>();
    buttons.setSpacing(8);
    auto& damage = buttons.add<wb::Button>("Damage");
    auto& heal = buttons.add<wb::Button>("Heal");
    auto& points = buttons.add<wb::Button>("Score");
    auto& pauseButton = buttons.add<wb::Button>("Pause");
    damage.onClick([&] { health.setValue(health.value() - 17); });
    heal.onClick([&] { health.setValue(health.value() + 25); });
    points.onClick([&] { score.setValue(score.value() + 1250); });

    // Pause: a dialog in the overlay. The theme's Dialog.pause rule pops it in and fades it out;
    // Resume, Escape or the pad's B close it.
    auto& pause = app.window().overlay().add<wb::Dialog>("Paused");
    pause.setTag("pause");
    pause.add<wb::Label>("The game is paused.");
    pause.addButton("Resume", wb::Dialog::Accepted, true);
    pauseButton.onClick([&] { pause.open(); });

    // The world page: the view on the left, the minimap, the compass and the terminal on the right.
    auto& worldPage = shell.add<wb::Row>();
    worldPage.layout().stretch = 1;
    worldPage.setSpacing(12);
    worldPage.setPadding(wb::Insets::all(12));
    worldPage.setVisible(false, wb::Transition::Immediate);

    auto& left = worldPage.add<wb::Column>();
    left.layout().stretch = 1;
    left.setSpacing(8);
    auto& world = left.add<WorldView>();
    world.layout().stretch = 1;
    auto& spawn = left.add<wb::Button>("Spawn damage (Space)");
    spawn.onClick([&] { world.spawnDamage(); });

    auto& side = worldPage.add<wb::Column>();
    side.setSpacing(8);
    auto& minimap = side.add<wb::Minimap>();
    minimap.layout().preferred = wb::Size{150, 150};
    auto pixels = mapPixels();
    const wb::TextureId mapTex = ctx.createTexture({128, 128, wb::PixelFormat::RGBA8}, pixels);
    minimap.setMap(mapTex, {-16, -16, 32, 32}).setRange(12);
    auto& compass = side.add<wb::Compass>();
    compass.layout().preferred = wb::Size{240, 28};
    std::array<wb::MarkerId, kTargets> mapMarkers{};
    for (auto& id : mapMarkers) id = minimap.addMarker({});
    const wb::MarkerId bearingMarker = compass.addMarker({.bearing = 0});
    const wb::MarkerId bearingMarker2 = compass.addMarker({.bearing = 0, .tint{255, 200, 80, 255}});

    // The terminal: a WorldScreen with two Buttons, shown as a plate that forwards clicks as uv.
    wb::WorldScreen screen(ctx, {.size = kScreen, .pixelsPerUnit = 1, .title = "terminal"});
    std::array<int, 2> terminalClicks{};
    auto& terminalText = side.add<wb::Label>("terminal: 0 / 0");
    for (std::size_t i = 0; i < 2; ++i) {
        auto& b = screen.content().add<wb::Button>(i == 0 ? "A" : "B");
        const wb::Rect r = kScreenButtons[i];
        b.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h};
        b.onClick([&terminalClicks, &terminalText, i] {
            ++terminalClicks[i];
            terminalText.setText("terminal: " + std::to_string(terminalClicks[0]) + " / " +
                                 std::to_string(terminalClicks[1]));
        });
    }
    auto plateBytes = platePixels();
    const wb::TextureId plateTex = ctx.createTexture({160, 100, wb::PixelFormat::RGBA8}, plateBytes);
    auto& plate = side.add<TerminalPlate>(plateTex, screen);

    // The minimap and the compass follow the camera each frame. The 3D world has y up on the
    // ground; the minimap's plane has y down (south) and bearings turn clockwise, so every
    // world point is fed as (x, -y).
    auto onPlane = [](wb::Vec3 w) { return wb::Vec2{w.x, -w.y}; };
    world.onMoved = [&] {
        const wb::Vec2 at = onPlane(world.camera().eye());
        const float heading = wb::Compass::bearing(at, {0, 0});
        minimap.setView(at, heading);
        compass.setHeading(heading);
        for (std::size_t i = 0; i < kTargets; ++i)
            minimap.moveMarker(mapMarkers[i], onPlane(targetAt(i, world.time())));
        const wb::Vec2 t0 = onPlane(targetAt(0, world.time())), t1 = onPlane(targetAt(1, world.time()));
        compass.setMarkerBearing(bearingMarker, wb::Compass::bearing(at, t0));
        compass.setMarkerBearing(bearingMarker2, wb::Compass::bearing(at, t1));
    };

    // The tabs switch the pages; the world ticks only while it shows.
    tabs.currentChanged.connect([&](std::optional<std::size_t> index) {
        const bool onWorld = index && *index == 1;
        page.setVisible(!onWorld, wb::Transition::Immediate);
        worldPage.setVisible(onWorld, wb::Transition::Immediate);
        world.setActive(onWorld);
    });

    const bool smoke = SDL_getenv("WIDGETBOX_APP_HEADLESS") != nullptr &&
                       SDL_getenv("WIDGETBOX_APP_SMOKE_ITERATIONS") != nullptr;
    if (smoke) damage.clicked.emit();
    const int code = app.run();
    if (smoke && code == 0) {
        const float shown = health.displayedValue();
        const bool animated = health.value() == 83 && shown < 100 && shown >= 83 &&
                              health.trailingValue() >= shown && icon.renderTransform().rotate > 0 &&
                              ctx.animator().running() > 0;
        if (!animated) {
            SDL_Log("hud-check-failed");
            return 1;
        }
        // The pause dialog: a close takes effect at once, and the theme's fade-out (0.2 s) keeps
        // painting it until it ends.
        const auto advance = [&ctx](int frames) {
            for (int i = 0; i < frames; ++i) ctx.update(1.0 / 60);
        };
        pause.open();
        advance(18);  // 0.3 s: the pop-in has ended
        const bool opened = pause.isOpen() && !pause.exiting();
        pause.accept();
        const bool closedAtOnce = !pause.isOpen() && pause.exiting();
        advance(6);  // 0.1 s into the fade
        const bool fading = !pause.isOpen() && pause.exiting();
        advance(9);  // 0.25 s: past its end
        const bool faded = !pause.exiting() && !pause.visible();
        if (!(opened && closedAtOnce && fading && faded)) {
            SDL_Log("hud-check-failed (pause) opened=%d closed=%d fading=%d faded=%d", opened ? 1 : 0,
                    closedAtOnce ? 1 : 0, fading ? 1 : 0, faded ? 1 : 0);
            return 1;
        }
        SDL_Log("hud-ready");
        // Show the world, lay it out, and throw one damage number through the projector.
        page.setVisible(false, wb::Transition::Immediate);
        worldPage.setVisible(true, wb::Transition::Immediate);
        ctx.update(0);
        world.advance(0);
        world.onMoved();
        world.spawnDamage();
        // The target farthest to the side of the 3D view: its compass marker is on that side.
        bool sideOk = false;
        {
            std::size_t farthest = 0;
            float farX = 0;
            for (std::size_t i = 0; i < kTargets; ++i) {
                const auto pr = world.projectPoint(targetAt(i, world.time()));
                if (pr && !pr->behind && std::fabs(pr->viewport.x - 0.5f) > std::fabs(farX)) {
                    farthest = i;
                    farX = pr->viewport.x - 0.5f;
                }
            }
            const wb::Vec2 at = onPlane(world.camera().eye());
            const float rel = std::fmod(wb::Compass::bearing(at, onPlane(targetAt(farthest, world.time()))) -
                                            compass.heading() + 540.f, 360.f) - 180.f;
            sideOk = farX != 0 && (rel > 0) == (farX > 0);
        }
        // A real click on the main window over the plate's first button: TerminalPlate maps it to
        // uv and forwards it to the screen (laid out by the updates above).
        {
            const wb::Rect pb = plate.bounds(), b0 = kScreenButtons[0];
            const wb::Vec2 at{pb.x + (b0.x + b0.w / 2) / kScreen.w * pb.w,
                              pb.y + (b0.y + b0.h / 2) / kScreen.h * pb.h};
            for (wb::PointerAction a : {wb::PointerAction::Move, wb::PointerAction::Down, wb::PointerAction::Up})
                ctx.queueEvent(app.window().id(), wb::PointerEvent{a, wb::PointerType::Mouse, at, 0});
            ctx.update(0);
        }
        const bool worldOk = world.names().anchorCount() == kTargets && world.numbers().liveCount() > 0 &&
                             terminalClicks[0] == 1 && terminalClicks[1] == 0 && sideOk;
        if (!worldOk) {
            SDL_Log("hud-check-failed (world) anchors=%llu live=%llu clicks=%d/%d side=%d",
                    static_cast<unsigned long long>(world.names().anchorCount()),
                    static_cast<unsigned long long>(world.numbers().liveCount()), terminalClicks[0],
                    terminalClicks[1], sideOk ? 1 : 0);
            return 1;
        }
        SDL_Log("hud-world-ready");
    }
    ctx.destroyTexture(mapTex);
    ctx.destroyTexture(plateTex);
    return code;
}

}  // namespace

int main() try {
    const int code = runDemo();
    // The smoke test requires this after hud-world-ready: the screen and the app went cleanly.
    if (code == 0 && SDL_getenv("WIDGETBOX_APP_HEADLESS") != nullptr &&
        SDL_getenv("WIDGETBOX_APP_SMOKE_ITERATIONS") != nullptr)
        SDL_Log("hud-demo-exit");
    return code;
} catch (const std::exception& e) {
    std::fprintf(stderr, "hud_demo: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n",
                 e.what());
    return 1;
}
