// The scene editor: a WYSIWYG designer for game screens whose design surface is live WidgetBox
// widgets, shown in the plain dark theme, in a pixel-art skin, or both side by side.
//
// Usage: widgetbox_scene_editor [--tour [folder]]
//   --tour   runs a scripted walk through the editor without a window (headless) and exits with
//            0 when every check passed; the tour saves its scene in `folder` (default: the
//            system's temporary folder).
#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>
#include <string_view>

#include <widgetbox/app.hpp>
#include <widgetbox/main.hpp>

#include "core/editor.hpp"
#include "core/skin_art.hpp"

int main(int argc, char** argv) try {
    bool tour = false;
    std::string tourDir;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--tour") {
            tour = true;
            if (i + 1 < argc && std::string_view(argv[i + 1]).substr(0, 2) != "--") tourDir = argv[++i];
        }
    }

    wb::App app(wb::AppOptions{.title = "WidgetBox Scene Editor", .size = {1600, 900}, .headless = tour});
    wb::Context& ctx = app.context();
    // The skin's pixel art and the Image nodes' picture, drawn at startup and named through the
    // texture resolver (the skin theme asks for texture("skin/...")).
    scene_editor::SkinArt art(ctx);
    ctx.setTextureResolver(art.resolver());

    int result = 0;
    {
        scene_editor::Editor editor(app.window(), {.files = app.fileSystem(),
                                                   .skinPath = scene_editor::skinThemePath(),
                                                   .quit = [&app] { app.quit(); }});
        if (tour) {
            if (tourDir.empty()) tourDir = std::filesystem::temp_directory_path().string();
            std::filesystem::create_directories(tourDir);
            result = scene_editor::runTour(editor, ctx, tourDir);
            std::printf("scene-editor-exit code=%d\n", result);
        } else {
            result = app.run();
        }
    }
    ctx.setTextureResolver({});
    return result;
} catch (const std::exception& e) {
    std::fprintf(stderr, "scene_editor: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
    return 1;
}
