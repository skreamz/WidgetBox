// Installed-package consumer: a headless wb::App with one label renders a frame.
#include <cstdio>
#include <cstdlib>
#include <exception>

#include <widgetbox/app.hpp>
#include <widgetbox/main.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/widgets.hpp>
#if WB_CONSUMER_TEXT
#include <widgetbox/text.hpp>
#endif
#if WB_CONSUMER_CODE
#include <widgetbox/code.hpp>
#endif

static_assert(WB_SDL3_HAS_TEXT == WB_CONSUMER_TEXT,
              "widgetbox::sdl3 has text exactly when the text component was found");
#if WB_CONSUMER_CODE
static_assert(WB_CODE_HAS_FONT == WB_CONSUMER_TEXT,
              "widgetbox::code embeds the code font exactly when it links the text component");
#endif

int main(int, char*[]) try {
#if !defined(_WIN32)
    // A test: its App's AT-SPI bridge (Linux) stays off the developer's real D-Bus.
    ::unsetenv("DBUS_SESSION_BUS_ADDRESS");
    ::unsetenv("AT_SPI_BUS_ADDRESS");
#endif
    wb::App app{wb::AppOptions{.headless = true}};
    app.window().root().add<wb::Label>("Installed");
    for (int i = 0; i < 3; ++i) app.iterate(false);
    if (app.frameCount() < 1) {
        std::fprintf(stderr, "consumer: no frame was rendered\n");
        return 1;
    }
#if WB_CONSUMER_TEXT
    if (dynamic_cast<wb::text::FontSystem*>(&app.context().fonts()) == nullptr) {
        std::fprintf(stderr, "consumer: the font provider is not wb::text::FontSystem\n");
        return 1;
    }
#endif
#if WB_CONSUMER_CODE
    // Links widgetbox::code; the built-in lexers are registered by later 2f-1 tasks.
    std::printf("consumer: lua lexer %s\n", wb::code::lexerForName("lua") ? "found" : "not built in");
#endif
    std::printf("consumer: %llu frame(s)\n", static_cast<unsigned long long>(app.frameCount()));
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "consumer: %s\n", e.what());
    return 1;
}
