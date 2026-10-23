// Hello world: a centred card with a counter, a second window and a quit button. Mobile-ready:
// built with wb_add_app, it also runs on Android and iOS, where the page keeps a 16-unit margin
// inside the safe area and the buttons a phone has no use for are left out.
#include <cstdio>
#include <exception>

#include <widgetbox/app.hpp>
#include <widgetbox/main.hpp>
#include <widgetbox/widgets.hpp>

int main(int, char**) try {
    wb::App app{"Hello, WidgetBox", {720, 480}};

    // Start from the dark theme and add a card style and a muted text style.
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    const auto& k = theme->tokens();
    theme->rule({"Panel", "card"}, {.radius = k.radiusLg, .padding = wb::Insets::all(24),
                                    .shadow = k.elevation2});
    theme->rule({"Label", "title"}, {.fontSize = 24});
    theme->rule({"Label", "muted"}, {.foreground = k.palette.textMuted});
    app.context().setTheme(theme);

    // Vertical centring: stretchy spacers above and below the card.
    auto& page = app.window().root().add<wb::Column>();
    page.setPadding(wb::Insets::all(16));
    page.add<wb::Widget>().layout().stretch = 1;
    auto& card = page.add<wb::Panel>();
    card.setTag("card");
    card.setSpacing(12);
    card.layout().crossAlign = wb::Align::Center;
    card.layout().maxSize.w = 420;
    // On the desktop the card keeps its 420-unit width (as before phones were supported); on a
    // phone it may be narrower, so it fits the screen.
    if (!app.mobile()) card.layout().minSize.w = 420;
    page.add<wb::Widget>().layout().stretch = 1;

    card.add<wb::Label>("Hello, WidgetBox").setTag("title");
    card.add<wb::Label>("A retained-mode GUI that draws its own widgets and looks the same everywhere.")
        .setWrap(true)
        .setTag("muted");
    auto& counter = card.add<wb::Label>("Not clicked yet");

    auto& buttons = card.add<wb::Row>();
    buttons.setSpacing(8);
    int clicks = 0;
    auto& click = buttons.add<wb::Button>("Click me");
    click.setTag("primary");
    click.onClick([&] { counter.setText("Clicked " + std::to_string(++clicks) + " times"); });
    // Phones have no extra OS windows, and apps there are closed by the system, not a button.
    if (app.supportsMultipleWindows()) {
        buttons.add<wb::Button>("New window").onClick([&] {
            auto& w = app.context().createWindow({.title = "Second window", .size = {360, 240}, .detached = true});
            auto& col = w.root().add<wb::Column>();
            col.add<wb::Widget>().layout().stretch = 1;
            col.add<wb::Label>("This is a second window").layout().crossAlign = wb::Align::Center;
            col.add<wb::Widget>().layout().stretch = 1;
        });
    }
    if (!app.mobile()) {
        auto& quit = buttons.add<wb::Button>("Quit");
        quit.setTag("danger");
        quit.onClick([&] { app.quit(); });
    }

    return app.run();
} catch (const std::exception& e) {
    std::fprintf(stderr, "hello_world: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
    return 1;
}
