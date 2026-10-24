// Theme switcher: dark and light themes loaded from hot-reloaded .wbtheme files, UI zoom, a
// scoped theme on one panel, and every Layer 1 widget in both themes.
//
// The themes live in themes/ next to this file (WB_THEME_DIR, or the WIDGETBOX_THEME_DIR
// environment variable). Edit themes/dark.wbtheme, light.wbtheme or widgets.wbtheme while the
// example runs: the change shows within half a second, and a mistake shows in the status line
// while the last good look is kept.
#include <cstddef>
#include <cstdio>
#include <exception>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>

#include <widgetbox/app.hpp>
#include <widgetbox/image.hpp>
#include <widgetbox/scroll_area.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/theme_file.hpp>
#include <widgetbox/widgets.hpp>

namespace {

std::string themeDir() {
    if (const char* dir = SDL_getenv("WIDGETBOX_THEME_DIR"); dir && *dir) return dir;
    return WB_THEME_DIR;
}

wb::Panel& addSample(wb::Widget& samples, const char* name, const wb::ImageAsset* logo) {
    auto& panel = samples.add<wb::Panel>();
    panel.layout().stretch = 1;
    panel.setSpacing(8);

    auto& title = panel.add<wb::Row>();
    title.setSpacing(8);
    if (logo) title.add<wb::Image>(*logo).setTooltip("logo.svg, rasterised at 2 px per unit");
    title.add<wb::Label>(name).setTag("heading");
    panel.add<wb::Label>("Body text, wrapped to the width of the panel.").setWrap(true).setTag("muted");

    auto& buttons = panel.add<wb::Row>();
    buttons.setSpacing(8);
    buttons.add<wb::Button>("Normal").setTooltip("Button");
    buttons.add<wb::Button>("Primary").setTooltip("Button.primary").setTag("primary");
    buttons.add<wb::Button>("Danger").setTooltip("Button.danger").setTag("danger");
    auto& disabled = buttons.add<wb::Button>("Disabled").setTooltip("Button:disabled");
    disabled.setEnabled(false);

    // A framed group (Panel.frame: a border, no fill).
    auto& group = panel.add<wb::Panel>();
    group.setTag("frame");
    auto& toggles = group.add<wb::Row>();
    toggles.setSpacing(12);
    toggles.add<wb::Checkbox>("Checkbox", true);
    toggles.add<wb::Radio>("Radio A", true);
    toggles.add<wb::Radio>("Radio B");

    auto& slider = panel.add<wb::Slider>(0.f, 1.f, 0.4f);
    auto& bar = panel.add<wb::ProgressBar>();
    bar.setValue(slider.value());
    slider.onChange([&bar](float v) { bar.setValue(v); });
    panel.add<wb::TextField>().setPlaceholder("Type here");
    panel.add<wb::Separator>();

    auto& list = panel.add<wb::ScrollArea>();
    list.setSpacing(4);
    // Fills the panel's remaining height (a small preferred height, then the stretch), so the
    // 20 lines scroll.
    list.layout().preferred.h = 60;
    list.layout().stretch = 1;
    for (int i = 1; i <= 20; ++i) list.add<wb::Label>("Scrolled line " + std::to_string(i));
    return panel;
}

// The first diagnostic of either file (dark first), or the all-clear.
std::string statusText(const wb::ThemeFile& dark, const wb::ThemeFile& light) {
    for (const wb::ThemeFile* f : {&dark, &light})
        if (!f->diagnostics().empty()) return f->diagnostics().front().format();
    return "Theme files OK - edit themes/*.wbtheme to restyle live";
}

}  // namespace

int main() try {
    wb::App app{"Theme switcher", {960, 720}};
    wb::Context& ctx = app.context();
    const std::string dir = themeDir();

    // App::loadTheme logs every diagnostic itself; this callback only refreshes the status line,
    // which does not exist yet during the two initial parses.
    wb::Label* status = nullptr;
    wb::ThemeFile* darkFile = nullptr;
    wb::ThemeFile* lightFile = nullptr;
    auto refreshStatus = [&] {
        if (status && darkFile && lightFile) status->setText(statusText(*darkFile, *lightFile));
    };
    wb::ThemeFileOptions options;
    options.onDiagnostics = [&](std::span<const wb::ThemeDiagnostic>) { refreshStatus(); };
    darkFile = &app.loadTheme(dir + "/dark.wbtheme", options);
    lightFile = &app.loadTheme(dir + "/light.wbtheme", options);
    const auto dark = darkFile->theme();
    const auto light = lightFile->theme();
    ctx.setTheme(dark);
    for (wb::ThemeFile* f : {darkFile, lightFile})
        f->reloaded.connect([&refreshStatus, f] {
            SDL_Log("theme_switcher: reloaded %s", f->path().c_str());
            refreshStatus();
        });

    // One SVG asset, shared by both panels. Destroyed before the App (and its Context).
    std::optional<wb::ImageAsset> logo;
    if (std::optional<std::string> svg = wb::sdl3::readFile(dir + "/logo.svg"))
        logo = wb::loadImage(ctx, std::as_bytes(std::span(*svg)), 2);

    auto& page = app.window().root().add<wb::Column>();
    page.setSpacing(16);
    page.setPadding(wb::Insets::all(16));

    auto& header = page.add<wb::Row>();
    header.setSpacing(8);
    auto& darkButton = header.add<wb::Button>("Dark");
    auto& lightButton = header.add<wb::Button>("Light");
    darkButton.setTag("primary");
    // The window background and the left panel follow the context theme; the right panel is
    // scoped to the opposite theme, so the two always differ.
    wb::Widget* sampleRight = nullptr;
    auto choose = [&](bool useDark) {
        ctx.setTheme(useDark ? dark : light);
        sampleRight->setTheme(useDark ? light : dark);
        darkButton.setTag(useDark ? "primary" : "");
        lightButton.setTag(useDark ? "" : "primary");
    };
    darkButton.onClick([&] { choose(true); });
    lightButton.onClick([&] { choose(false); });
    header.add<wb::Spacer>();
    static constexpr float kZoom[] = {0.9f, 1.f, 1.25f, 1.5f};
    header.add<wb::Dropdown>(std::vector<std::string>{"90 %", "100 %", "125 %", "150 %"})
        .setSelected(1)
        .setTooltip("UI zoom")
        .onChange([&ctx](int i) {
            if (i >= 0 && static_cast<std::size_t>(i) < std::size(kZoom)) ctx.setUserScale(kZoom[i]);
        });

    status = &page.add<wb::Label>("");
    status->setTag("muted");
    status->setWrap(true);
    refreshStatus();

    // Two equal columns that fill the rest of the window.
    auto& samples = page.add<wb::Row>();
    samples.setSpacing(16);
    samples.layout().stretch = 1;
    const wb::ImageAsset* logoPtr = logo && *logo ? &*logo : nullptr;
    addSample(samples, "Context theme", logoPtr);
    sampleRight = &addSample(samples, "Scoped theme (opposite)", logoPtr);
    sampleRight->setTheme(light);

    return app.run();
} catch (const std::exception& e) {
    std::fprintf(stderr, "theme_switcher: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
    return 1;
}
