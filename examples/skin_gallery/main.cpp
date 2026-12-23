// Skin gallery (Layer 3d): every game-facing widget skinned from skins.wbtheme. Its textures are
// pixel art generated at startup (three button states, boxes, a tick, a dash, a dot, bars, a knob,
// chevrons, a cross, a grip, a panel, a focus ring and an 8-frame flame sheet), each named
// "ui/<name>" through a TextureResolver, so the theme names them with texture("ui/<name>"). They
// resolve at density 0.5 (two layout units per texel) and the theme samples them nearest
// (image-rendering: pixelated). badge.svg is an image() skin: the ThemeFile rasterises it at the
// window's scale, so it stays sharp where the pixel art is chunky. One button also gets a code
// skin (Widget::setSkin) on top of the theme. See docs/guides/skinning.md.
//
// By default it runs through wb::App (the SDL3 renderer). With --vulkan the same window runs on
// wb::vulkan: an SDL Vulkan window, wb::vulkan::Device, Renderer and Presenter. The theme file is
// read in place with hot reload (WIDGETBOX_THEME_DIR overrides the folder).
//
// Flags: --vulkan; --frames <n> (default 120) and --exit, which quits after n frames and then
// checks the run (the smoke tests run "--frames 120 --exit" under the offscreen video driver):
//   - always: the theme file parsed with no diagnostic; the last frame's draw data samples every
//     texture the visible widgets name, the code skin's and the SVG badge's, some with nearest
//     filtering; the flame flipbook showed more than one frame (wb::App steps real time, so its
//     check also updates 0.15 s on after the loop);
//   - --vulkan: the renderer created its two samplers and no pipeline after the first frame, and
//     validation (where the layer is installed) reported nothing.
// A failed check prints "gallery-check-failed: <why>" and exits with 1. Without a Vulkan loader or
// a device that presents to the window, --vulkan prints why and exits with 77 (1 with
// WB_REQUIRE_GPU set). A theme diagnostic is logged as "<file>:<line>:<column>: error: ..." (or
// "warning:"), which the smoke tests also fail on.
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>

#include <widgetbox/app.hpp>
#include <widgetbox/combo_box.hpp>
#include <widgetbox/command.hpp>
#include <widgetbox/dialog.hpp>
#include <widgetbox/hud.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/number_field.hpp>
#include <widgetbox/scroll_area.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/skin.hpp>
#include <widgetbox/splitter.hpp>
#include <widgetbox/tab_bar.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/theme_file.hpp>
#include <widgetbox/toast.hpp>
#include <widgetbox/toolbar.hpp>
#include <widgetbox/widgets.hpp>
#if WB_SKIN_GALLERY_VULKAN
#include <widgetbox/vulkan.hpp>
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif
// After vulkan.hpp: SDL then uses <vulkan/vulkan_core.h>'s handle types.
#include <SDL3/SDL_vulkan.h>
#endif

namespace {

constexpr wb::Size kWindowSize{820, 620};
// Texture pixels per layout unit of the pixel art: each texel is two layout units.
constexpr float kArtDensity = 0.5f;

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
                                     "' (usage: widgetbox_skin_gallery [--vulkan] [--frames <n>] [--exit])");
        }
    }
    return o;
}

// The folder of skins.wbtheme and badge.svg, read in place (WIDGETBOX_THEME_DIR overrides it).
std::string themeDir() {
    if (const char* dir = SDL_getenv("WIDGETBOX_THEME_DIR"); dir && *dir) return dir;
    return WB_SKIN_GALLERY_DIR;
}

// ---- The generated pixel art ----

// An RGBA8 image being drawn texel by texel.
struct Art {
    int w = 0, h = 0;
    std::vector<std::byte> px;

    Art(int width, int height) : w(width), h(height), px(static_cast<std::size_t>(width * height * 4)) {}

    void set(int x, int y, wb::Color c) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const auto i = static_cast<std::size_t>((y * w + x) * 4);
        px[i] = std::byte{c.r};
        px[i + 1] = std::byte{c.g};
        px[i + 2] = std::byte{c.b};
        px[i + 3] = std::byte{c.a};
    }
    void rect(int x, int y, int rw, int rh, wb::Color c) {
        for (int j = y; j < y + rh; ++j)
            for (int i = x; i < x + rw; ++i) set(i, j, c);
    }
    // A one-texel outline with the corners cut (a rounded pixel-art frame), filled with `fill`.
    void frame(int x, int y, int rw, int rh, wb::Color line, wb::Color fill) {
        rect(x + 1, y + 1, rw - 2, rh - 2, fill);
        rect(x + 1, y, rw - 2, 1, line);
        rect(x + 1, y + rh - 1, rw - 2, 1, line);
        rect(x, y + 1, 1, rh - 2, line);
        rect(x + rw - 1, y + 1, 1, rh - 2, line);
    }
    // A disc of radius r centred on the texel grid's (cx, cy).
    void disc(float cx, float cy, float r, wb::Color c) {
        for (int j = 0; j < h; ++j)
            for (int i = 0; i < w; ++i)
                if (std::hypot(static_cast<float>(i) + 0.5f - cx, static_cast<float>(j) + 0.5f - cy) <= r) set(i, j, c);
    }
};

constexpr wb::Color kInk{34, 20, 44, 255};

// Three button states side by side, 12 x 12 each: normal, hover, pressed.
Art buttonsArt() {
    Art a(36, 12);
    struct State {
        wb::Color face, light, shade;
    };
    const std::array<State, 3> states{{{{196, 92, 52, 255}, {236, 148, 92, 255}, {132, 52, 36, 255}},
                                       {{222, 120, 64, 255}, {255, 186, 120, 255}, {150, 64, 40, 255}},
                                       {{150, 64, 40, 255}, {120, 48, 32, 255}, {196, 92, 52, 255}}}};
    for (int s = 0; s < 3; ++s) {
        const State& st = states[static_cast<std::size_t>(s)];
        const int x = s * 12;
        a.frame(x, 0, 12, 12, kInk, st.face);
        a.rect(x + 2, 1, 8, 1, st.light);  // the lit top edge
        a.rect(x + 1, 2, 1, 7, st.light);
        a.rect(x + 2, 9, 8, 2, st.shade);  // the shaded bottom edge
    }
    return a;
}

Art boxArt() {
    Art a(8, 8);
    a.frame(0, 0, 8, 8, kInk, {226, 218, 200, 255});
    a.rect(1, 1, 6, 1, {255, 252, 240, 255});
    return a;
}

Art roundArt() {
    Art a(8, 8);
    a.disc(4, 4, 4, kInk);
    a.disc(4, 4, 3, {226, 218, 200, 255});
    return a;
}

Art tickArt() {
    Art a(8, 8);
    const wb::Color g{40, 150, 70, 255};
    constexpr std::array<std::pair<int, int>, 7> kStroke{{{1, 4}, {2, 5}, {3, 6}, {4, 5}, {5, 4}, {6, 3}, {7, 2}}};
    for (const auto& [x, y] : kStroke) {
        a.set(x, y, g);
        a.set(x, y - 1, g);
    }
    return a;
}

Art dashArt() {
    Art a(8, 8);
    a.rect(1, 3, 6, 2, {40, 150, 70, 255});
    return a;
}

Art dotArt() {
    Art a(8, 8);
    a.disc(4, 4, 2.2f, {40, 150, 70, 255});
    return a;
}

// A track and a fill, 8 x 4 each.
Art barArt() {
    Art a(8, 4);
    a.frame(0, 0, 8, 4, kInk, {60, 52, 70, 255});
    return a;
}
Art fillArt() {
    Art a(8, 4);
    a.frame(0, 0, 8, 4, kInk, {240, 160, 60, 255});
    a.rect(1, 1, 6, 1, {255, 220, 110, 255});
    return a;
}

Art knobArt() {
    Art a(8, 8);
    a.disc(4, 4, 4, kInk);
    a.disc(4, 4, 3, {240, 200, 120, 255});
    a.set(3, 2, {255, 250, 220, 255});
    return a;
}

// Marks: drawn in white, so mark-tint colours them.
Art chevronDownArt() {
    Art a(8, 8);
    for (int i = 0; i < 4; ++i) {
        a.set(1 + i, 2 + i, {255, 255, 255, 255});
        a.set(6 - i, 2 + i, {255, 255, 255, 255});
    }
    return a;
}
Art chevronRightArt() {
    Art a(8, 8);
    for (int i = 0; i < 4; ++i) {
        a.set(2 + i, 1 + i, {255, 255, 255, 255});
        a.set(2 + i, 6 - i, {255, 255, 255, 255});
    }
    return a;
}
Art crossArt() {
    Art a(8, 8);
    for (int i = 1; i < 7; ++i) {
        a.set(i, i, {255, 255, 255, 255});
        a.set(7 - i, i, {255, 255, 255, 255});
    }
    return a;
}
Art gripArt() {
    Art a(8, 8);
    for (int y = 1; y < 8; y += 3)
        for (int x = 1; x < 8; x += 3) a.set(x, y, {255, 255, 255, 255});
    return a;
}

Art panelArt() {
    Art a(12, 12);
    a.frame(0, 0, 12, 12, kInk, {52, 44, 64, 255});
    a.rect(2, 1, 8, 1, {96, 84, 116, 255});
    a.rect(1, 2, 1, 8, {96, 84, 116, 255});
    return a;
}

// The focus ring: a hollow 2-texel frame (drawn untinted, outside the focused widget).
Art ringArt() {
    Art a(8, 8);
    a.frame(0, 0, 8, 8, {255, 230, 120, 255}, {0, 0, 0, 0});
    a.frame(1, 1, 6, 6, {255, 200, 80, 255}, {0, 0, 0, 0});
    return a;
}

// Eight 8 x 8 frames of a flickering flame, four per row.
Art flameArt() {
    Art a(32, 16);
    const std::array<int, 8> heights{5, 6, 7, 6, 5, 7, 6, 4};
    const std::array<int, 8> sway{0, 1, 0, -1, 0, 1, -1, 0};
    for (int f = 0; f < 8; ++f) {
        const int ox = (f % 4) * 8, oy = (f / 4) * 8;
        const int top = 8 - heights[static_cast<std::size_t>(f)];
        for (int y = top; y < 8; ++y) {
            const float t = static_cast<float>(y - top) / static_cast<float>(8 - top);  // 0 at the tip
            const int half = static_cast<int>(std::lround(0.5f + 2.5f * t));
            const int cx = 4 + (y < top + 2 ? sway[static_cast<std::size_t>(f)] : 0);
            for (int x = cx - half; x < cx + half; ++x) {
                const int edge = std::min(x - (cx - half), cx + half - 1 - x);
                const wb::Color c = edge == 0 ? wb::Color{200, 40, 30, 255}
                                    : edge == 1 ? wb::Color{250, 140, 40, 255}
                                                : wb::Color{255, 236, 120, 255};
                a.set(ox + x, oy + y, c);
            }
        }
    }
    return a;
}

// Every generated texture, by the name the theme uses ("ui/<name>").
struct ArtSet {
    struct Entry {
        wb::TextureId id{wb::TextureId::Invalid};
        wb::Size size{};
    };
    std::map<std::string, Entry, std::less<>> byName;

    explicit ArtSet(wb::Context& ctx) {
        const std::array<std::pair<const char*, Art>, 16> art{{
            {"ui/buttons", buttonsArt()},
            {"ui/box", boxArt()},
            {"ui/round", roundArt()},
            {"ui/tick", tickArt()},
            {"ui/dash", dashArt()},
            {"ui/dot", dotArt()},
            {"ui/bar", barArt()},
            {"ui/fill", fillArt()},
            {"ui/knob", knobArt()},
            {"ui/chevron-down", chevronDownArt()},
            {"ui/chevron-right", chevronRightArt()},
            {"ui/cross", crossArt()},
            {"ui/grip", gripArt()},
            {"ui/panel", panelArt()},
            {"ui/ring", ringArt()},
            {"ui/flame", flameArt()},
        }};
        for (const auto& [name, a] : art) {
            const wb::TextureId id = ctx.createTexture({a.w, a.h, wb::PixelFormat::RGBA8}, a.px);
            if (id == wb::TextureId::Invalid) throw std::runtime_error(std::string("cannot create ") + name);
            byName[name] = {id, {static_cast<float>(a.w), static_cast<float>(a.h)}};
        }
    }

    wb::TextureId id(std::string_view name) const {
        const auto it = byName.find(name);
        return it == byName.end() ? wb::TextureId::Invalid : it->second.id;
    }

    // The resolver the Context calls (inside update(), and while the theme parses): the whole
    // texture at the art's density. The map outlives the Context's use of it (see run()).
    wb::TextureResolver resolver() const {
        return [this](std::string_view name) -> std::optional<wb::TextureRef> {
            const auto it = byName.find(name);
            if (it == byName.end()) return std::nullopt;
            return wb::TextureRef{.texture = it->second.id, .textureSize = it->second.size, .density = kArtDensity};
        };
    }
};

// ---- The gallery ----

struct Gallery {
    wb::Button* flame = nullptr;
    wb::Button* badge = nullptr;
    wb::Button* coded = nullptr;
    // The textures the visible widgets draw (the menu's and the dialog's show only when opened).
    std::vector<std::string_view> visibleNames;
};

// A labelled row of the gallery.
wb::Row& section(wb::Column& page, const char* title) {
    auto& row = page.add<wb::Row>();
    row.setSpacing(12);
    auto& label = row.add<wb::Label>(title);
    label.layout().preferred.w = 110;
    label.layout().crossAlign = wb::Align::Center;
    return row;
}

Gallery buildGallery(wb::Context& ctx, wb::Window& window, const ArtSet& art) {
    Gallery g;
    auto& page = window.root().add<wb::Column>();
    page.setSpacing(10).setPadding(wb::Insets::all(16));

    // Buttons: per-state skins that cross-fade (Button, :hover, :pressed in the theme), a flame
    // flipbook, the SVG badge and a code skin.
    auto& buttons = section(page, "Buttons");
    buttons.add<wb::Button>("Play");
    buttons.add<wb::Button>("Options");
    g.flame = &buttons.add<wb::Button>("Burning");
    g.flame->setTag("flame");
    g.badge = &buttons.add<wb::Button>("SVG badge");
    g.badge->setTag("badge");
    // A code skin wins over the theme: the panel art, tinted gold while hovered.
    g.coded = &buttons.add<wb::Button>("Code skin");
    const wb::NineSlice panel{.slice = wb::Insets::all(4), .name = ctx.textureName("ui/panel")};
    g.coded->setSkin(wb::PartSkin{.skin = panel, .imageFilter = wb::TextureFilter::Nearest});
    g.coded->setSkin("", wb::WidgetState::Hovered, wb::PartSkin{.skinTint = wb::Color{255, 220, 120, 255}});
    // A Tab, as a keyboard user would press it: the first button takes focus with its ring shown
    // (a focus-ring-skin; rings show while focus moves by keyboard).
    ctx.queueEvent(window.id(), wb::KeyEvent{wb::Key::Tab, true, false, {}});

    // Toggles: indicator boxes with image marks, and a switch whose knob slides along a bar.
    auto& toggles = section(page, "Toggles");
    toggles.add<wb::Checkbox>("Sound", true);
    toggles.add<wb::Checkbox>("Mixed").setIndeterminate(true);
    toggles.add<wb::Radio>("Easy", true);
    toggles.add<wb::Radio>("Hard");
    toggles.add<wb::Switch>("Music").setChecked(true);

    // Ranges: a revealed fill, a knob, and a HUD bar with its lag and gain.
    auto& ranges = section(page, "Ranges");
    auto& slider = ranges.add<wb::Slider>(0.f, 1.f, 0.6f);
    slider.layout().preferred.w = 160;
    slider.setAccessibleName("Volume");  // a focusable widget without text: named for screen readers
    auto& progress = ranges.add<wb::ProgressBar>();
    progress.setValue(0.4f);
    progress.layout().preferred.w = 140;
    auto& health = ranges.add<wb::ValueBar>();
    health.layout().preferred = wb::Size{160, 12};
    health.layout().crossAlign = wb::Align::Center;
    health.setValueImmediate(0.8f).setValue(0.45f);  // a hit: the lag trails the fill

    // Fields: selections, a value fill and arrow marks.
    auto& fields = section(page, "Fields");
    auto& text = fields.add<wb::TextField>("Selected text");
    text.selectAll();
    text.setAccessibleName("Text");
    auto& number = fields.add<wb::NumberField>(7);
    number.setRange(0, 10);
    number.setAccessibleName("Number");
    fields.add<wb::Dropdown>(std::vector<std::string>{"Windowed", "Fullscreen"}).setAccessibleName("Display mode");
    fields.add<wb::ComboBox>(std::vector<std::string>{"Red", "Blue"}, "Team").setAccessibleName("Team");

    // Containers: tabs with close marks, a scrolled area, a splitter with a grip mark, and a
    // toolbar too narrow for its buttons (its overflow chevron is a mark).
    auto& containers = section(page, "Containers");
    auto& tabs = containers.add<wb::TabBar>();
    for (const char* t : {"Map", "Items", "Quests"}) tabs.addTab({.text = t, .closable = true});
    tabs.layout().preferred.w = 260;
    auto& scroll = containers.add<wb::ScrollArea>();
    scroll.layout().preferred = wb::Size{120, 70};
    scroll.setAccessibleName("Save slots");
    auto& inside = scroll.add<wb::Column>();
    for (int i = 1; i <= 8; ++i) inside.add<wb::Label>("Save slot " + std::to_string(i));
    auto& split = containers.add<wb::Splitter>();
    split.layout().preferred = wb::Size{140, 70};
    split.add<wb::Label>("Left");
    split.add<wb::Label>("Right");

    auto& more = section(page, "More");
    auto& bar = more.add<wb::Toolbar>();
    bar.layout().preferred.w = 110;
    for (const char* id : {"gallery.a", "gallery.b", "gallery.c", "gallery.d", "gallery.e"})
        bar.addCommand(ctx.commands().add(id, id).setIcon(wb::Icon{art.id("ui/knob"), {16, 16}}));
    // The flame sheet's first frame, upscaled with nearest sampling (Image.pixel in the theme).
    auto& image = more.add<wb::Image>(art.id("ui/flame"), wb::Size{48, 48}, wb::Rect{0, 0, 0.25f, 0.5f});
    image.setTag("pixel");
    // A menu (a checked command's tick, a submenu's arrow) and a resizable dialog (its card and
    // grip), opened on demand.
    auto& menuButton = more.add<wb::Button>("Menu...");
    auto& menu = window.overlay().add<wb::Menu>();
    menu.addCommand(ctx.commands().add("gallery.vsync", "V-Sync").setCheckable(true).setChecked(true));
    menu.addSubmenu("Difficulty").addAction("Nightmare", [] {});
    menuButton.onClick([&menu, &menuButton] { menu.showBelow(menuButton); });
    auto& dialogButton = more.add<wb::Button>("Dialog...");
    auto& dialog = window.overlay().add<wb::Dialog>("Quit the game?");
    dialog.add<wb::Label>("Unsaved progress is lost.");
    dialog.setResizable(true);
    dialogButton.onClick([&dialog] { dialog.open(); });

    // A toast (its accent and its close mark) that stays until closed.
    wb::notify(window, "Achievement unlocked", {.seconds = 0});

    g.visibleNames = {"ui/buttons", "ui/box", "ui/round", "ui/tick", "ui/dash",  "ui/dot",
                      "ui/bar",     "ui/fill", "ui/knob", "ui/chevron-down", "ui/cross", "ui/grip",
                      "ui/panel",   "ui/ring", "ui/flame"};
    return g;
}

// The first texture-sampling command's uv origin of `id`: which flipbook frame was drawn.
std::optional<wb::Vec2> firstUv(const wb::DrawList& dl, wb::TextureId id) {
    for (const wb::DrawCmd& c : dl.commands) {
        if (c.texture != id || c.indexCount == 0) continue;
        wb::Vec2 lo{1e9f, 1e9f};
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            const wb::Vertex& v = dl.vertices[dl.indices[c.indexOffset + i]];
            lo = {std::min(lo.x, v.uv.x), std::min(lo.y, v.uv.y)};
        }
        return lo;
    }
    return std::nullopt;
}

// Tracks the flame flipbook's frames across the run (from the draw data).
struct FlipbookWatch {
    std::set<std::pair<float, float>> seen;
    void sample(const wb::DrawList& dl, wb::TextureId flame) {
        if (std::optional<wb::Vec2> uv = firstUv(dl, flame)) seen.insert({uv->x, uv->y});
    }
};

// The smoke checks every run with --exit makes: the theme, and the window's draw data, painted
// again now.
std::string checkRun(wb::Context& ctx, wb::Window& window, const wb::ThemeFile& file, const ArtSet& art,
                     const Gallery& g, const FlipbookWatch& flipbook) {
    if (!file.ok()) return "the theme file did not parse";
    if (!file.diagnostics().empty()) return "the theme file has diagnostics: " + file.diagnostics().front().format();
    const wb::DrawList& dl = ctx.paintWindow(window);
    std::set<wb::TextureId> drawn;
    bool nearest = false;
    for (const wb::DrawCmd& c : dl.commands) {
        if (c.indexCount == 0) continue;
        drawn.insert(c.texture);
        nearest = nearest || c.filter == wb::TextureFilter::Nearest;
    }
    for (std::string_view name : g.visibleNames)
        if (!drawn.contains(art.id(name))) return "nothing draws " + std::string(name);
    if (!nearest) return "no command samples nearest (image-rendering: pixelated)";
    const std::optional<wb::NineSlice>& badge = g.badge->style().skin;
    if (!badge || badge->texture == wb::TextureId::Invalid) return "the SVG badge has no skin";
    if (!drawn.contains(badge->texture)) return "the SVG badge's texture is not drawn";
    if (std::abs(badge->density - ctx.largestWindowScale()) > 1e-3f)
        return "the SVG badge is not rasterised at the window's scale";
    const std::optional<wb::NineSlice>& flame = g.flame->style().skin;
    if (!flame || flame->frames.count != 8) return "the flame button has no 8-frame flipbook";
    if (flipbook.seen.size() < 2) return "the flame flipbook never changed frame";
    return {};
}

int failCheck(const std::string& why) {
    SDL_Log("gallery-check-failed: %s", why.c_str());
    return 1;
}

int runApp(const Options& o) {
    wb::App app{wb::AppOptions{.title = "WidgetBox skin gallery", .size = kWindowSize}};
    // The art and the resolver before the theme, so its texture() names resolve while it parses.
    const ArtSet art(app.context());
    app.context().setTextureResolver(art.resolver());
    wb::ThemeFile& file = app.loadTheme(themeDir() + "/skins.wbtheme");
    const Gallery g = buildGallery(app.context(), app.window(), art);
    FlipbookWatch flipbook;
    const wb::TextureId flame = art.id("ui/flame");
    while (app.iterate(true)) {
        if (o.exitAfter) {
            flipbook.sample(app.context().paintWindow(app.window()), flame);
            if (app.frameCount() >= o.frames) app.quit(0);
        }
    }
    std::string why;
    if (o.exitAfter) {
        // wb::App steps real time, and a headless run takes a fraction of a second: one more
        // update 0.15 s on (more than a frame at 10 a second) shows the flipbook move on.
        app.context().update(0.15);
        flipbook.sample(app.context().paintWindow(app.window()), flame);
        if (app.frameCount() < o.frames) why = "the app quit before its frames";
        else why = checkRun(app.context(), app.window(), file, art, g, flipbook);
    }
    // The resolver captures `art`: drop it before `art` goes (the App's Context outlives it).
    app.context().setTextureResolver({});
    if (!o.exitAfter) return 0;
    if (!why.empty()) return failCheck(why);
    SDL_Log("gallery-ready (%llu frames, wb::App, %llu flipbook frames seen)",
            static_cast<unsigned long long>(app.frameCount()), static_cast<unsigned long long>(flipbook.seen.size()));
    return 0;
}

#if WB_SKIN_GALLERY_VULKAN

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
// installed), a Renderer and a Presenter. Members are destroyed bottom up: the ThemeFile, the
// Presenter, then the Context (after detaching the renderer and the resolver), the art, the
// Platform, the Renderer, the Device and SDL.
class VulkanGallery {
public:
    ~VulkanGallery() {
        if (presenter_) presenter_->waitIdle();
        file_.reset();
        presenter_.reset();
        ctx_.setTextureResolver({});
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
        sdl_.window = SDL_CreateWindow("WidgetBox skin gallery (Vulkan)", static_cast<int>(kWindowSize.w),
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

        wb::Window& w = ctx_.createWindow({.title = "WidgetBox skin gallery", .size = kWindowSize,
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

        // The art and the resolver before the theme, as in runApp. The window's scale is known
        // (syncWindows), so the ThemeFile rasterises badge.svg at it.
        art_.emplace(ctx_);
        ctx_.setTextureResolver(art_->resolver());
        wb::ThemeFileOptions fo;
        fo.onDiagnostics = [](std::span<const wb::ThemeDiagnostic> ds) {
            for (const wb::ThemeDiagnostic& d : ds) SDL_Log("%s", d.format().c_str());
        };
        file_ = std::make_unique<wb::ThemeFile>(ctx_, themeDir() + "/skins.wbtheme", std::move(fo));
        ctx_.setTheme(file_->theme());
        const Gallery g = buildGallery(ctx_, w, *art_);
        FlipbookWatch flipbook;
        const wb::TextureId flame = art_->id("ui/flame");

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
            if (o.exitAfter) {
                flipbook.sample(ctx_.paintWindow(w), flame);
                if (presented >= o.frames) running = false;
            }
        }
        presenter_->waitIdle();
        if (!o.exitAfter) return 0;

        if (presented < o.frames) return failCheck("the window closed before its frames");
        if (const std::string why = checkRun(ctx_, w, *file_, *art_, g, flipbook); !why.empty())
            return failCheck(why);
        const wb::vulkan::Renderer::Stats& s = renderer_->stats();
        // The linear and the nearest sampler, made with the device's renderer: never mid-frame.
        if (s.samplersCreated != 2) return failCheck("expected 2 samplers, got " + std::to_string(s.samplersCreated));
        if (s.pipelinesCreated != pipelinesAfterFirst) return failCheck("a pipeline was created after the first frame");
        if (device_->messageCount(wb::vulkan::MessageSeverity::Warning) != 0)
            return failCheck("Vulkan validation reported messages");
        SDL_Log("gallery-ready (%llu frames, wb::vulkan on %.*s: %llu flipbook frames seen, %llu draw calls)",
                static_cast<unsigned long long>(presented), static_cast<int>(device_->deviceName().size()),
                device_->deviceName().data(), static_cast<unsigned long long>(flipbook.seen.size()), static_cast<unsigned long long>(s.drawCalls));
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
    std::optional<ArtSet> art_;
    wb::Context ctx_;
    std::unique_ptr<wb::vulkan::Presenter> presenter_;
    std::unique_ptr<wb::ThemeFile> file_;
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

#if WB_SKIN_GALLERY_VULKAN && defined(__GNUC__)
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
    std::fprintf(stderr, "skin_gallery: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
    return 1;
}
