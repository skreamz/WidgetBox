// The scene editor: a WYSIWYG designer for game screens whose design surface is live WidgetBox
// widgets, shown in the plain dark theme, in a pixel-art skin, or both side by side.
//
// - Panels in a dock space: Palette (the eight node types; drag one onto the canvas, or
//   double-click it to add it to the selected Panel), Hierarchy (the scene's tree; drag rows to
//   reorder or to move into a Panel; F2 renames), Canvas, Inspector (a property grid; with
//   several nodes selected an edit writes them all), Skin and Console.
// - Canvas: click selects (Primary+click adds or removes), dragging moves the selection, the
//   handles of a single node resize it, Escape during a drag cancels it, the arrow keys nudge
//   (Shift: by 8 units, a grid step) and Delete removes. View has Show Grid and Snap to Grid;
//   Look chooses Plain, Skinned or Both (the start).
// - Skin: the skin theme's source, parsed again 0.3 s after the last edit. A theme that does not
//   parse keeps the last good one and lists its errors, with lines, in the Console.
//   Primary+S in it saves the file.
// - Play (F5): the canvas widgets take input as in a game and report it to the Console; F5
//   returns to editing.
// - Files: Primary+N, Primary+O, Primary+S and Primary+Shift+S (.wbscene); Primary+Z undoes,
//   Primary+Shift+Z or Primary+Y redoes; Primary+X, C, V, D and A cut, copy, paste, duplicate
//   and select all; Primary+Q (or closing the window) quits. Unsaved changes to the scene or the
//   skin are asked about first.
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
#include "core/format.hpp"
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

    // The system's own file dialogs, except in the tour (a smoke run: no dialog may open). The
    // editor shell example keeps the WidgetBox dialog, so both are shown.
    wb::App app(wb::AppOptions{
        .title = "WidgetBox Scene Editor", .size = {1600, 900}, .headless = tour, .nativeFileDialogs = !tour});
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
            if (tourDir.empty()) {
                const std::u8string temp = std::filesystem::temp_directory_path().u8string();
                tourDir.assign(temp.begin(), temp.end());  // UTF-8, as every path of the editor
            }
            std::filesystem::create_directories(scene_editor::filePath(tourDir));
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
