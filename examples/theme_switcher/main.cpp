// Theme switcher: dark and light themes, UI zoom, and a scoped theme on one panel.
#include <cstdio>
#include <exception>
#include <string>

#include <widgetbox/app.hpp>
#include <widgetbox/widgets.hpp>

namespace {

// A built-in theme plus the muted label style the samples use.
std::shared_ptr<const wb::Theme> withMuted(std::shared_ptr<const wb::Theme> base) {
    auto t = std::make_shared<wb::Theme>(*base);
    t->rule({"Label", "muted"}, {.foreground = t->tokens().palette.textMuted});
    t->rule({"Label", "heading"}, {.fontSize = 18});
    return t;
}

wb::Panel& addSample(wb::Widget& grid, int column, const char* name, std::shared_ptr<const wb::Theme> theme) {
    auto& panel = grid.add<wb::Panel>();
    panel.layout().gridColumn = column;
    panel.setSpacing(8);
    panel.setTheme(std::move(theme));
    panel.add<wb::Label>(name).setTag("heading");
    panel.add<wb::Label>("Body text, wrapped to the width of the panel.").setWrap(true).setTag("muted");
    panel.add<wb::Button>("Normal");
    panel.add<wb::Button>("Primary").setTag("primary");
    panel.add<wb::Button>("Disabled").setEnabled(false);
    return panel;
}

}  // namespace

int main() try {
    wb::App app{"Theme switcher", {900, 520}};
    wb::Context& ctx = app.context();
    const auto dark = withMuted(wb::themes::dark());
    const auto light = withMuted(wb::themes::light());
    ctx.setTheme(dark);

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
    header.add<wb::Widget>().layout().stretch = 1;
    for (int percent : {90, 100, 125, 150})
        header.add<wb::Button>(std::to_string(percent) + " %").onClick([&ctx, percent] {
            ctx.setUserScale(static_cast<float>(percent) / 100.f);
        });

    auto& grid = page.add<wb::Grid>();
    grid.setColumns({1, 1});
    grid.setSpacing({16, 16});
    grid.layout().stretch = 1;
    addSample(grid, 0, "Context theme", nullptr);
    sampleRight = &addSample(grid, 1, "Scoped theme (opposite)", light);

    return app.run();
} catch (const std::exception& e) {
    std::fprintf(stderr, "theme_switcher: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
    return 1;
}
