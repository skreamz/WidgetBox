// Theme switcher: four themes (dark and light, each at the default and the editor density)
// loaded from hot-reloaded .wbtheme files, UI zoom, a scoped theme on one panel, and every
// Layer 1 widget in both colour schemes, with one of each Layer 2d-1 editing widget (a
// NumberField scrubbed by its DragLabel, a ComboBox, a ColorButton, an indeterminate Checkbox and
// ProgressBar, a vertical Slider) and a Layer 2e-1 TextEdit with its find bar open and the Layer
// 2e-2 hooks shown (line numbers, gutter markers, a squiggle of each diagnostic class, a highlight,
// a box and a folded region), so the theme files style them too. The TextEdit holds a C++ sample
// with a Layer 2f-1 CodeEditor (widgetbox::code, no language services): its syntax colours come
// from the theme files' TextSpan.<class> rules (the $syntax-* tokens) and its font from
// TextEdit.code.
//
// The themes live in themes/ next to this file (WB_THEME_DIR, or the WIDGETBOX_THEME_DIR
// environment variable). Edit themes/dark.wbtheme, light.wbtheme, editor_dark.wbtheme,
// editor_light.wbtheme or widgets.wbtheme while the example runs: the change shows within half
// a second, and a mistake shows in the status line while the last good look is kept.
#include <array>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>

#include <widgetbox/app.hpp>
#include <widgetbox/button_group.hpp>
#include <widgetbox/color.hpp>
#include <widgetbox/color_picker.hpp>
#include <widgetbox/combo_box.hpp>
#include <widgetbox/image.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/number_field.hpp>
#include <widgetbox/scroll_area.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/text_edit.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/theme_file.hpp>
#include <widgetbox/widgets.hpp>
#if WB_HAVE_CODE
#include <widgetbox/code.hpp>
#endif

namespace {

std::string themeDir() {
    if (const char* dir = SDL_getenv("WIDGETBOX_THEME_DIR"); dir && *dir) return dir;
    return WB_THEME_DIR;
}

// A sample panel; its TextEdit goes to `textEdit` (the caller attaches the code editor).
wb::Panel& addSample(wb::Widget& samples, const char* name, const wb::ImageAsset* logo, wb::TextEdit*& textEdit) {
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
    toggles.add<wb::Checkbox>("Mixed").setIndeterminate(true).setTooltip("Checkbox, indeterminate");

    // Each focusable widget without text of its own gets an accessible name (screen readers).
    auto& slider = panel.add<wb::Slider>(0.f, 1.f, 0.4f);
    slider.setAccessibleName("Slider");
    auto& bar = panel.add<wb::ProgressBar>();
    bar.setValue(slider.value());
    slider.onChange([&bar](float v) { bar.setValue(v); });
    panel.add<wb::TextField>().setPlaceholder("Type here");

    // The editing widgets: a number field scrubbed by its label (or by dragging the field), a
    // combo box, a translucent colour button (its checker shows), a vertical slider and an
    // indeterminate progress bar.
    auto& fields = panel.add<wb::Row>();
    fields.setSpacing(8);
    auto& valueLabel = fields.add<wb::DragLabel>("Value");
    auto& number = fields.add<wb::NumberField>(0.5);
    number.setRange(0, 1).setDecimals(2).setTooltip("NumberField");
    valueLabel.setTarget(&number);
    number.setAccessibleName("Value");
    auto& quality = fields.add<wb::ComboBox>(std::vector<std::string>{"Low", "Medium", "High"}, "Medium");
    quality.setTooltip("ComboBox").layout().stretch = 1;
    quality.setAccessibleName("Quality");
    fields.add<wb::ColorButton>(wb::ColorF{0.2f, 0.5f, 0.9f, 0.6f}).setTooltip("ColorButton").setAccessibleName("Color");
    auto& busy = panel.add<wb::Row>();
    busy.setSpacing(8);
    auto& vertical = busy.add<wb::Slider>(0.f, 1.f, 0.7f);
    vertical.setOrientation(wb::Orientation::Vertical).setTooltip("Slider, vertical");
    vertical.layout().preferred.h = 64;
    vertical.setAccessibleName("Vertical slider");
    auto& working = busy.add<wb::ProgressBar>();
    working.setIndeterminate(true).setTooltip("ProgressBar, indeterminate");
    working.layout().stretch = 1;
    working.layout().crossAlign = wb::Align::Center;

    // A TextEdit (Layer 2e-1) of C++ with its find bar open on "line": the current line, the
    // selection, the matches and the bar's toggles and status come from the theme files. Its Layer
    // 2e-2 hooks are styled by them too: the gutter's line numbers (TextEdit::line-number and
    // ::line-number-current), a breakpoint and a warning marker (GutterMarker.breakpoint,
    // .warning), a squiggle of each diagnostic class (TextDecoration.error, .warning, .info,
    // .hint), a highlight and a box (TextDecoration.highlight, .box), and a folded region (its
    // arrow, TextEdit::fold-marker, and the box after its line, TextEdit::fold). With the code
    // module, main() attaches a CodeEditor: the syntax colours (TextSpan.<class>) and the code
    // font (TextEdit.code) come from the theme files too.
    auto& editor = panel.add<wb::TextEdit>(
        "#include <string> // the first line\n"
        "int main(int argc, char** argv) { // a line\n"
        "    if (argc > 0x10) { // folded\n"
        "        return 1;\n"
        "    }\n"
        "    return std::string(\"ok\\n\").size(); // error warning info hint\n"
        "}");
    textEdit = &editor;
    editor.setAccessibleName("Code sample");
    editor.setWrapMode(wb::WrapMode::Viewport).setHeightInLines(4, 4).setTooltip("TextEdit");
    editor.setLineNumbers(true).addGutter("marks", 12);
    editor.setGutterMarker("marks", 0, wb::GutterMarker{.cls = "breakpoint", .icon = std::nullopt, .text = {},
                                                        .tooltip = "GutterMarker.breakpoint"});
    editor.setGutterMarker("marks", 5, wb::GutterMarker{.cls = "warning", .icon = std::nullopt, .text = {},
                                                        .tooltip = "GutterMarker.warning"});
    std::vector<wb::TextDecoration> decorations;
    std::size_t col = editor.document().lineText(5).find("error");
    for (const char* cls : {"error", "warning", "info", "hint"}) {
        const std::size_t len = std::string_view(cls).size();
        decorations.push_back({{{5, col}, {5, col + len}}, cls, wb::DecorationKind::Squiggle,
                               std::string("TextDecoration.") + cls});
        col += len + 1;
    }
    decorations.push_back({{{0, 2}, {0, 10}}, "highlight", wb::DecorationKind::Highlight,
                           "TextDecoration.highlight"});
    decorations.push_back({{{1, 4}, {1, 8}}, "box", wb::DecorationKind::Box, "TextDecoration.box"});
    editor.setDecorations(editor.decorationLayer("samples"), std::move(decorations));
    editor.setFoldRegions({{2, 4}});
    editor.fold(2);
    editor.openFind();
    editor.setSearch("line", {});
    panel.add<wb::Separator>();

    auto& list = panel.add<wb::ScrollArea>();
    list.setSpacing(4);
    list.setAccessibleName("Scrolled lines");
    // Fills the panel's remaining height (a small preferred height, then the stretch), so the
    // 20 lines scroll.
    list.layout().preferred.h = 60;
    list.layout().stretch = 1;
    for (int i = 1; i <= 20; ++i) list.add<wb::Label>("Scrolled line " + std::to_string(i));
    return panel;
}

// The first diagnostic of the four files (in load order: dark, light, editor dark, editor
// light), or the all-clear.
std::string statusText(std::span<wb::ThemeFile* const> files) {
    for (const wb::ThemeFile* f : files)
        if (!f->diagnostics().empty()) return f->diagnostics().front().format();
    return "Theme files OK - edit themes/*.wbtheme to restyle live";
}

}  // namespace

int main() try {
    wb::App app{"Theme switcher", {960, 720}};
    wb::Context& ctx = app.context();
    const std::string dir = themeDir();

    // App::loadTheme logs every diagnostic itself; this callback only refreshes the status line,
    // which does not exist yet during the four initial parses.
    wb::Label* status = nullptr;
    // dark, light, editor dark, editor light.
    std::array<wb::ThemeFile*, 4> files{};
    auto refreshStatus = [&] {
        if (status && files[3]) status->setText(statusText(files));
    };
    wb::ThemeFileOptions options;
    options.onDiagnostics = [&](std::span<const wb::ThemeDiagnostic>) { refreshStatus(); };
    const char* const names[] = {"/dark.wbtheme", "/light.wbtheme", "/editor_dark.wbtheme",
                                 "/editor_light.wbtheme"};
    for (std::size_t i = 0; i < files.size(); ++i) files[i] = &app.loadTheme(dir + names[i], options);
    // Each file keeps one Theme object for its whole life, so the choice just picks one.
    bool useDark = true, editorDensity = false;
    auto themeFor = [&](bool darkTheme) {
        return files[(editorDensity ? 2 : 0) + (darkTheme ? 0 : 1)]->theme();
    };
    ctx.setTheme(themeFor(true));
    for (wb::ThemeFile* f : files)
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
    // Dark and Light: a segmented pair, the current theme's button checked.
    auto& darkButton = header.add<wb::Button>("Dark");
    auto& lightButton = header.add<wb::Button>("Light");
    wb::ButtonGroup themeGroup;
    themeGroup.add(darkButton);
    themeGroup.add(lightButton);
    darkButton.setChecked(true);
    auto& densityButton = header.add<wb::Button>("Density: Default");
    // The window background and the left panel follow the context theme; the right panel is
    // scoped to the opposite theme, so the two always differ.
    wb::Widget* sampleRight = nullptr;
    auto choose = [&] {
        ctx.setTheme(themeFor(useDark));
        sampleRight->setTheme(themeFor(!useDark));
        densityButton.setText(editorDensity ? "Density: Editor" : "Density: Default");
    };
    darkButton.onClick([&] { useDark = true; choose(); });
    lightButton.onClick([&] { useDark = false; choose(); });
    densityButton.onClick([&] { editorDensity = !editorDensity; choose(); });
    header.add<wb::Spacer>();
    static constexpr float kZoom[] = {0.9f, 1.f, 1.25f, 1.5f};
    header.add<wb::Dropdown>(std::vector<std::string>{"90 %", "100 %", "125 %", "150 %"})
        .setSelected(1)
        .setTooltip("UI zoom")
        .onChange([&ctx](std::size_t i) {
            if (i < std::size(kZoom)) ctx.setUserScale(kZoom[i]);
        })
        .setAccessibleName("UI zoom");

    status = &page.add<wb::Label>("");
    status->setTag("muted");
    status->setWrap(true);
    refreshStatus();

    // Two equal columns that fill the rest of the window.
    auto& samples = page.add<wb::Row>();
    samples.setSpacing(16);
    samples.layout().stretch = 1;
    const wb::ImageAsset* logoPtr = logo && *logo ? &*logo : nullptr;
    wb::TextEdit* leftEdit = nullptr;
    wb::TextEdit* rightEdit = nullptr;
    addSample(samples, "Context theme", logoPtr, leftEdit);
    sampleRight = &addSample(samples, "Scoped theme (opposite)", logoPtr, rightEdit);
    sampleRight->setTheme(themeFor(false));
#if WB_HAVE_CODE
    // Each sample's C++ highlighted by a CodeEditor (no services, so no diagnostics gutter; the
    // sample's own fold region stays). Destroyed before the App.
    std::vector<std::unique_ptr<wb::code::CodeEditor>> codeEditors;
    for (wb::TextEdit* te : {leftEdit, rightEdit})
        codeEditors.push_back(std::make_unique<wb::code::CodeEditor>(
            *te, wb::code::CodeOptions{.uri = "file:///theme_switcher/sample.cpp",
                                       .lexer = wb::code::cppLexer(),
                                       .indentFolding = false,
                                       .diagnosticsGutter = false}));
#endif

    return app.run();
} catch (const std::exception& e) {
    std::fprintf(stderr, "theme_switcher: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
    return 1;
}
