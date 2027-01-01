// Editor shell: the Layer 2a editor chrome around a Layer 2c dock space, at the editor density
// (themes::editorDark()).
//
// - A menu bar with mnemonics (Alt+F, Alt+E, Alt+V, Alt+W; F10 enters the bar): File (New, Open...,
//   Save on Primary+S, Save As..., a Recent submenu, Quit), Edit (Undo and Redo; Cut, Copy and Paste
//   for the focused text, through Window::performEdit; Rename on F2: the selected object's name is
//   edited in place in the Hierarchy, whose model refuses an empty name and another object's),
//   View (a checkable Show Toolbar, Save Layout, Load Layout, Reset Layout, a radio group of four themes, Language and Right-to-left Layout) and Window
//   (a checkable item per panel: checked shows it, unchecked closes it; and Dock To... for the
//   active panel: move into any window and click a dock target).
// - View > Language shows WidgetBox's own texts (dialogs, the find bar, the inspector's menus) in
//   English or French, from assets/fr.strings, with French numbers, dates and month names. The
//   shell's own menus stay English: docs/guides/languages.md says how an app translates its own.
// - View > Right-to-left Layout mirrors the whole shell while it runs (Context::setLayoutDirection),
//   with its English texts; the code in Script goes on reading from the left.
// - An emoji typed or pasted anywhere shows in colour where the system has an emoji font that apps
//   can read (wb::text::addSystemEmoji; the smoke run goes without).
// - A toolbar of the same commands, so menus, toolbar buttons and shortcuts share one state. It
//   sits in a narrow panel, so the commands that do not fit go to its overflow menu (the chevron
//   at its end, also reached with the arrow keys).
// - A DockSpace with Unity's default panels: Hierarchy (a TreeView) on the left, Scene, Game and
//   Notes tabbed in the centre, Project and Console tabbed below them, Inspector on the right.
//   Hierarchy and Inspector can be closed from their tabs (or the Window menu), Scene cannot.
//   Drag a tab onto a stack (its tab bar, its centre or one of its sides, or the markers) to
//   re-dock it, off every target to float it in a frame (drag the frame by its empty tab strip,
//   resize it by its edges), double-click a tab to maximise it, right-click a tab for its menu
//   (Maximize, Float, Dock Back, Dock To..., Close).
// - The Console is a read-only TextEdit (Layer 2e-1): each status message is appended as its
//   newest line (appendText, wrapped to the panel, the oldest lines dropped past 10 000); select
//   and copy work, and Primary+C with nothing selected copies the caret's line. Notes is an
//   editable TextEdit, wrapped: undo and redo of its own, several carets (Alt+click,
//   Alt+Shift+drag for a column), and its find bar (Primary+F; Primary+H with the replace row).
//   It shows TextEdit's Layer 2e-2 hooks: line numbers, a bookmarks gutter (a press toggles a
//   marker, coloured by the shell's GutterMarker.bookmark rule), folding by indentation (the
//   arrows, Primary+Shift+[ and Primary+Shift+]) and every TODO highlighted with the tooltip
//   "Task marker" and coloured through a span class; the folds and the TODO marks are refreshed
//   0.3 s after the last edit on a Context timer.
// - Script (Layer 2f-1, when the example is built with widgetbox::code), tabbed with Notes: a Lua
//   TextEdit made a code editor by wb::code::CodeEditor (syntax colours from the theme, the
//   bundled JetBrains Mono, auto-indent, bracket and quote pairing, Alt+Up/Down to move lines,
//   Primary+Shift+D to duplicate them, Primary+/ to comment them, line numbers, folding by
//   indentation and a diagnostics gutter) with a host language service for the game's Engine API
//   (EngineApiService, in engine_api_service.hpp): typing "Engine." lists spawn, destroy, find and log as snippets
//   (Enter inserts one with its first argument selected, Tab moves to the next), resting the
//   pointer on a member shows its signature, typing its arguments shows the signature hint with
//   the current one emphasised, F12 or Primary+click jumps to the member's name in the script's
//   "local Engine = { ... }" line, and every unknown Engine.<name> gets a warning squiggle and
//   gutter marker 0.3 s after the last edit.
//   With WB_SHELL_LSP set (Layer 2f-2, desktop builds of widgetbox::code with its LSP client) the
//   Script panel also talks to that language server: an LspClient started through
//   App::processLauncher() with the command WB_SHELL_LSP (the program, never split) followed by
//   WB_SHELL_LSP_ARGS split on spaces, its workspace root the build tree's tests/tmp/shell-lsp
//   (WB_SHELL_LSP_ROOT, created when missing), added as a second service above the Engine API's.
//   The end of the status line shows its state (or why it failed), Script's context menu offers
//   Restart Language Server, and closing the shell shuts the server down first.
// - Inspector, Console and Project are detachable: dropped off every target (outside the window
//   too) they tear off into their own OS window where the platform has more than one (a
//   window-sized ghost follows the pointer outside the windows), and their tabs drag back into
//   any window's stacks. Closing such a window closes its panels (Window brings them back). On
//   Wayland the compositor places the window, and a tab dragged out of it continues as the pick
//   mode of Dock To....
//   Phones and hosts without extra windows float them in frames instead.
// - The Inspector holds a text field (with a context menu). The text field does not consume
//   Alt+V, so the View menu's mnemonic works with it focused (not in Apple modifier mode, where
//   menu mnemonics are off). Whether the platform also types the "v" into the field is unchecked
//   for SDL3 on Linux (see the "From Layer 2a" section of
//   docs/superpowers/notes/2026-10-21-layer1a-followups.md).
// - Below it, the Layer 2d-2 property grid inspects the objects selected in the Hierarchy (a
//   TreeView in Multi selection: Primary+click adds an object). Each item is a SceneObject
//   described once with PropertyClass<SceneObject>: Name (refusing what Rename refuses,
//   through PropertyMeta::validate: the field says why and keeps the text), Description (a
//   multi-line "text" editor: Enter adds a line, Primary+Enter or leaving it sets the value),
//   Active (a Switch: the host's "switch" editor), Shown from (the first day seasonal content is
//   in the game, or empty for always: a DateField, typed or picked from its Calendar, the host's
//   "date" editor), Layer (an Enum), Tags (an array of strings: "+" adds one, drag an element's grip to reorder it,
//   right-click a row for its menu), then the Transform category (Position and Scale, the host's own Vec3 through
//   property(); Rotation, scrubbed by dragging its label), Rendering (Tint, Flags, Mesh (a Path:
//   type it, browse with "...", or drop an asset from the Project panel on it) and a "curve"
//   property drawn by a small host editor registered with setEditor) and Lighting (Light, a
//   nested object with an HDR colour, and Lights, an array of them). With several objects
//   selected, values that differ show a dash; an edit writes every object. Each gesture (a
//   scrub, a typed entry, a colour session, an array change) is one entry of the shell's undo
//   stack. The search field filters the rows by name; categories collapse by a click and stay so
//   across selections.
// - The Project panel lists assets; dragging one onto the Mesh field sets its path.
// - Open... and Save As... show WidgetBox's file dialog over the desktop file system
//   (App::fileSystem; Scenes *.scene and All files filters; the dialog moves by its title and
//   resizes by its edges); a toast names the chosen path. Nothing is read or written.
// - Save posts a success toast; Quit asks for confirmation in a modal dialog (confirm, with
//   Cancel as the default button).
// - Save Layout writes DockSpace::saveLayout()'s text to layout.wbdock in
//   SDL_GetPrefPath("WidgetBox", "editor_shell") (OS windows with their desktop positions); Load
//   Layout restores it from there (an OS window saved on a display that is gone comes back on the
//   nearest one); Reset Layout restores the layout the example started with.
//
// New adds an object to the Hierarchy through the undo stack, so Undo and Redo (from the menu,
// the toolbar or Primary+Z / Primary+Shift+Z) take it away and bring it back, as they do the
// inspector's edits. A focused text field or TextEdit has an undo of its own: its keys work on that
// alone, and the menu's Undo and Redo on it while it has something to undo or redo.
#include <algorithm>
#include <any>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <widgetbox/app.hpp>
#include <widgetbox/color.hpp>
#include <widgetbox/color_picker.hpp>
#include <widgetbox/combo_box.hpp>
#include <widgetbox/command.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/date_field.hpp>
#include <widgetbox/date_time.hpp>
#include <widgetbox/dialog.hpp>
#include <widgetbox/dock.hpp>
#include <widgetbox/drag_drop.hpp>
#include <widgetbox/event.hpp>
#include <widgetbox/file_dialog.hpp>
#include <widgetbox/file_system.hpp>
#include <widgetbox/geometry.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/list_view.hpp>
#include <widgetbox/main.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/number_field.hpp>
#include <widgetbox/painter.hpp>
#include <widgetbox/property.hpp>
#include <widgetbox/property_class.hpp>
#include <widgetbox/property_grid.hpp>
#include <widgetbox/region.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/splitter.hpp>
#include <widgetbox/strings.hpp>
#include <widgetbox/table_view.hpp>
#include <widgetbox/tab_bar.hpp>
#include <widgetbox/test_driver.hpp>
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif
#include <widgetbox/text_edit.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/timer.hpp>
#include <widgetbox/toast.hpp>
#include <widgetbox/toolbar.hpp>
#include <widgetbox/tree_view.hpp>
#include <widgetbox/undo.hpp>
#include <widgetbox/widgets.hpp>
#if WB_HAVE_CODE
#include <widgetbox/code.hpp>

#include "engine_api_service.hpp"
#endif
// The Script panel's language server (WB_SHELL_LSP): with widgetbox::code built with its LSP
// client (desktop), which also gives the shell its workspace root (WB_SHELL_LSP_ROOT).
#if WB_HAVE_CODE && defined(WB_CODE_HAS_LSP) && WB_CODE_HAS_LSP && defined(WB_SHELL_LSP_ROOT)
#define WB_SHELL_HAS_LSP 1
#else
#define WB_SHELL_HAS_LSP 0
#endif

namespace {

// Where Save Layout and Load Layout keep the layout (empty when SDL has no pref path).
std::string layoutPath() {
    char* dir = SDL_GetPrefPath("WidgetBox", "editor_shell");
    if (!dir) return {};
    std::string path = std::string(dir) + "layout.wbdock";
    SDL_free(dir);
    return path;
}

std::optional<std::string> loadText(const std::string& path) {
    std::size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) return std::nullopt;
    std::string text(static_cast<const char*>(data), size);
    SDL_free(data);
    return text;
}

wb::Button* buttonIn(const wb::Widget& w, std::string_view text) {
    for (wb::Button* b : w.findChildren<wb::Button>())
        if (b->text() == text) return b;
    return nullptr;
}

#if WB_HAVE_CODE
using editor_shell::EngineApiService;
#endif

#if WB_SHELL_HAS_LSP
// WB_SHELL_LSP_ARGS: the server's options, separated by spaces (the program itself is
// WB_SHELL_LSP, never split, so a path with spaces works).
std::vector<std::string> splitOnSpaces(std::string_view text) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == ' ') {
            ++i;
            continue;
        }
        const std::size_t end = std::min(text.find(' ', i), text.size());
        out.emplace_back(text.substr(i, end - i));
        i = end;
    }
    return out;
}

// The status line's text for the Script panel's language server.
std::string lspStatusText(wb::code::LspState state, const std::string& failure) {
    switch (state) {
    case wb::code::LspState::Starting: return "Language server: starting";
    case wb::code::LspState::Running: return "Language server: running";
    case wb::code::LspState::Stopping: return "Language server: stopping";
    case wb::code::LspState::Stopped: return "Language server: stopped";
    case wb::code::LspState::Failed: return "Language server failed: " + failure;
    }
    return {};
}
#endif

// The scene the Hierarchy shows: one SceneObject per item, described for the inspector by
// PropertyClass<SceneObject> (sceneObjectClass below).

// The host's own 3-component vector (WidgetBox has Vec2 only): shown as a Vector property
// through PropertyClass::property().
struct Vec3 {
    float x = 0, y = 0, z = 0;
};

enum class Layer { Default, Enemy, Player, UI, Water };

// The bits of SceneObject::flags (a Flags property).
inline constexpr std::uint32_t kStatic = 1, kNavigation = 2, kOccluder = 4;

struct Light {
    float intensity = 1;
    wb::ColorF color{1, 0.95f, 0.8f, 1};
    bool castShadows = true;
};

// An animation curve of four keys, edited by the host's "curve" editor (a Custom property).
struct Curve {
    std::array<float, 4> keys{0, 0.25f, 0.6f, 1};
    friend bool operator==(const Curve&, const Curve&) = default;
};

struct SceneObject {
    wb::ItemKey key = 0;  // its Hierarchy item (the name setter renames it)
    std::string name;
    bool active = true;
    Layer layer = Layer::Default;
    Vec3 position{};
    Vec3 scale{1, 1, 1};
    float rotation = 0;
    wb::ColorF tint{1, 1, 1, 1};
    std::uint32_t flags = 0;
    std::vector<std::string> tags;
    Light light;
    std::vector<Light> lights;
    std::string mesh;
    Curve curve;
    std::string description;  // a multi-line note (the "text" editor)
    // Seasonal content: the first day the object is in the game (nullopt: always). A Custom
    // property edited by the host's "date" editor, a DateField.
    std::optional<wb::Date> showFrom;
};

wb::PropertyValue vec3Value(const Vec3& v) {
    return wb::PropertyVector{{v.x, v.y, v.z, 0}, 3};
}

void setVec3(Vec3& v, const wb::PropertyValue& value) {
    const auto& p = std::get<wb::PropertyVector>(value);
    v = {static_cast<float>(p.v[0]), static_cast<float>(p.v[1]), static_cast<float>(p.v[2])};
}

// The project's assets, by path; the Project panel lists them and drags their path as the
// "editor/asset" text, which the Mesh field accepts for a .mesh asset.
inline constexpr std::string_view kAssetFormat = "editor/asset";
const std::vector<std::string> kAssets = {
    "/project/meshes/crate.mesh", "/project/meshes/hero.mesh", "/project/meshes/rock.mesh",
    "/project/textures/stone.png", "/project/scenes/main.scene"};

// The "curve" editor's preview: the curve's keys as a polyline in the text colour (a Label, so
// the theme's Label rule colours it). Mixed curves draw object 0's, dimmed.
class CurvePreview final : public wb::Label {
public:
    CurvePreview() : wb::Label("") {}
    void show(const Curve& c, bool mixed) {
        curve_ = c;
        mixed_ = mixed;
        invalidatePaint();
    }
    wb::Size measure(wb::Size /*available*/) override { return {40, 18}; }

protected:
    void paintContent(wb::Painter& p) override {
        const wb::Rect b = bounds();
        std::array<wb::Vec2, 4> pts{};
        for (std::size_t i = 0; i < pts.size(); ++i)
            pts[i] = {b.x + 2 + (b.w - 4) * static_cast<float>(i) / 3.f,
                      b.y + b.h - 2 - (b.h - 4) * curve_.keys[i]};
        wb::Color c = style().foreground;
        if (mixed_) c.a = static_cast<std::uint8_t>(c.a / 2);
        p.strokePolyline(pts, 1.5f, c);
    }

private:
    Curve curve_{};
    bool mixed_ = false;
};

// The curve of a value (the default curve for anything else).
Curve curveOf(const wb::PropertyValue& v) {
    const auto* c = std::get_if<wb::PropertyCustom>(&v);
    const auto* curve = c ? std::any_cast<Curve>(&c->value) : nullptr;
    return curve ? *curve : Curve{};
}

// The "curve" editor: the preview and a Reverse button that reverses each selected object's
// curve (one edit, through the row's context like every built-in editor).
wb::PropertyEditorFactory curveEditor() {
    wb::PropertyEditorFactory f;
    f.create = [](wb::Widget& parent, wb::PropertyEditorContext& ctx) -> wb::Widget& {
        auto& row = parent.add<wb::Row>();
        row.setSpacing(4);
        auto& preview = row.add<CurvePreview>();
        preview.layout().stretch = 1;
        preview.show(curveOf(ctx.value()), ctx.mixed());
        auto& reverse = row.add<wb::Button>("Reverse");
        reverse.setTooltip("Reverse the curve of every selected object");
        reverse.setEnabled(!ctx.readOnly());
        reverse.onClick([&ctx] {
            ctx.begin();
            ctx.previewEach([](const wb::PropertyValue& before, std::size_t) {
                Curve c = curveOf(before);
                Curve r;
                for (std::size_t i = 0; i < c.keys.size(); ++i)
                    r.keys[i] = 1 - c.keys[c.keys.size() - 1 - i];
                return wb::PropertyValue(wb::PropertyCustom{std::any(r)});
            });
            ctx.commit();
        });
        return row;
    };
    f.refresh = [](wb::Widget& editor, wb::PropertyEditorContext& ctx) {
        const auto& kids = editor.children();
        if (kids.size() < 2) return;
        if (auto* preview = dynamic_cast<CurvePreview*>(kids[0].get()))
            preview->show(curveOf(ctx.value()), ctx.mixed());
        kids[1]->setEnabled(!ctx.readOnly());
    };
    return f;
}

// The "switch" editor: a Switch for a Bool (Active), one edit per flip, disabled while the
// property is read-only. Several objects that differ show it off.
wb::PropertyEditorFactory switchEditor() {
    wb::PropertyEditorFactory f;
    f.create = [](wb::Widget& parent, wb::PropertyEditorContext& ctx) -> wb::Widget& {
        auto& sw = parent.add<wb::Switch>("");
        sw.layout().crossAlign = wb::Align::Start;
        sw.onToggle([&ctx](bool on) { ctx.apply(wb::PropertyValue(on)); });
        return sw;
    };
    f.refresh = [](wb::Widget& editor, wb::PropertyEditorContext& ctx) {
        auto* sw = dynamic_cast<wb::Switch*>(&editor);
        if (!sw) return;
        const wb::PropertyValue v = ctx.value();
        const bool* on = std::get_if<bool>(&v);
        sw->setChecked(!ctx.mixed() && on && *on);
        sw->setEnabled(!ctx.readOnly());
    };
    return f;
}

// The date of a "date" value (a PropertyCustom holding std::optional<wb::Date>); nullopt for
// anything else.
std::optional<wb::Date> dateOf(const wb::PropertyValue& v) {
    const auto* c = std::get_if<wb::PropertyCustom>(&v);
    const auto* d = c ? std::any_cast<std::optional<wb::Date>>(&c->value) : nullptr;
    return d ? *d : std::nullopt;
}

// The "date" editor: a DateField (typed, or picked from its Calendar); an empty field is no
// date. Disabled, popup button too, while the property is read-only. Several objects that differ
// show an empty field with a dash.
wb::PropertyEditorFactory dateEditor() {
    wb::PropertyEditorFactory f;
    f.create = [](wb::Widget& parent, wb::PropertyEditorContext& ctx) -> wb::Widget& {
        auto& field = parent.add<wb::DateField>();
        field.onDateChanged([&ctx](std::optional<wb::Date> d) {
            ctx.apply(wb::PropertyValue(wb::PropertyCustom{std::any(d)}));
        });
        return field;
    };
    f.refresh = [](wb::Widget& editor, wb::PropertyEditorContext& ctx) {
        auto* field = dynamic_cast<wb::DateField*>(&editor);
        if (!field) return;
        field->setDate(ctx.mixed() ? std::nullopt : dateOf(ctx.value()));
        field->textField().setPlaceholder(ctx.mixed() ? "\xE2\x80\x94" : "Always");
        field->setEnabled(!ctx.readOnly());  // the text field and the popup button both
    };
    return f;
}

// The Hierarchy's items. A name typed over a row goes to `rename`, which takes it (nullopt) or
// says why it can't be used.
class HierarchyModel final : public wb::TreeStore {
public:
    std::function<std::optional<std::string>(wb::ItemKey item, const std::string& name)> rename;

    std::optional<std::string> commitEdit(wb::ItemKey item, std::size_t, std::string text) override {
        return rename(item, text);
    }
};

// SceneObject for the inspector, member by member (PropertyClass is a helper, not reflection).
// `rename` is the name setter's hook (it renames the Hierarchy item); `checkName` says why a
// name may not be set (the Hierarchy's rule: not empty, not another object's), else nullopt.
wb::PropertyClass<SceneObject> sceneObjectClass(
    std::function<void(SceneObject&)> rename,
    std::function<std::optional<std::string>(const std::string&)> checkName) {
    wb::PropertyClass<Light> light;
    light.field("intensity", &Light::intensity, {.minimum = 0, .maximum = 10, .decimals = 2})
        .field("color", &Light::color, {.hdr = true})
        .field("castShadows", &Light::castShadows);

    const std::vector<wb::EnumItem> layers = {{"Default", 0}, {"Enemy", 1}, {"Player", 2},
                                              {"UI", 3}, {"Water", 4}};
    const std::vector<wb::EnumItem> flagBits = {
        {"Static", kStatic}, {"Navigation", kNavigation}, {"Occluder", kOccluder}};

    wb::PropertyClass<SceneObject> obj;
    obj.property(
           "name", wb::PropertyType::String, [](const SceneObject& o) { return wb::PropertyValue(o.name); },
           [onRename = std::move(rename)](SceneObject& o, const wb::PropertyValue& v) {
               o.name = std::get<std::string>(v);
               if (onRename) onRename(o);
           },
           {.validate = [check = std::move(checkName)](const wb::PropertyValue& v) -> std::optional<std::string> {
               const auto* name = std::get_if<std::string>(&v);
               return name && check ? check(*name) : std::nullopt;
           }})
        .field("description", &SceneObject::description,
               {.tooltip = "Notes on the object: Enter adds a line, Primary+Enter sets it"})
        .editor("text")
        .field("active", &SceneObject::active)
        .editor("switch")
        .property(
            "showFrom", wb::PropertyType::Custom,
            [](const SceneObject& o) { return wb::PropertyValue(wb::PropertyCustom{std::any(o.showFrom)}); },
            [](SceneObject& o, const wb::PropertyValue& v) { o.showFrom = dateOf(v); },
            {.tooltip = "Seasonal content: the first day the object is in the game (empty: always)",
             .equals = [](const std::any& a, const std::any& b) {
                 const auto* x = std::any_cast<std::optional<wb::Date>>(&a);
                 const auto* y = std::any_cast<std::optional<wb::Date>>(&b);
                 return x && y && *x == *y;
             }},
            "Shown from")
        .editor("date")
        .field("layer", &SceneObject::layer, {.enumItems = layers})
        .array("tags", &SceneObject::tags, wb::PropertyMeta{.tooltip = "Labels to find the object by"})
        .property(
            "position", wb::PropertyType::Vector,
            [](const SceneObject& o) { return vec3Value(o.position); },
            [](SceneObject& o, const wb::PropertyValue& v) { setVec3(o.position, v); },
            {.category = "Transform", .decimals = 2})
        .field("rotation", &SceneObject::rotation,
               {.category = "Transform",
                .tooltip = "Drag the label sideways to change the rotation",
                .minimum = -360,
                .maximum = 360,
                .dragSpeed = 1,
                .decimals = 1,
                .defaultValue = wb::PropertyValue(0.0)})
        .property(
            "scale", wb::PropertyType::Vector,
            [](const SceneObject& o) { return vec3Value(o.scale); },
            [](SceneObject& o, const wb::PropertyValue& v) { setVec3(o.scale, v); },
            {.category = "Transform", .decimals = 2})
        .field("tint", &SceneObject::tint, {.category = "Rendering"})
        .property(
            "flags", wb::PropertyType::Flags,
            [](const SceneObject& o) { return wb::PropertyValue(static_cast<std::int64_t>(o.flags)); },
            [](SceneObject& o, const wb::PropertyValue& v) {
                o.flags = static_cast<std::uint32_t>(std::get<std::int64_t>(v));
            },
            {.category = "Rendering", .enumItems = flagBits})
        .property(
            "mesh", wb::PropertyType::Path, [](const SceneObject& o) { return wb::PropertyValue(o.mesh); },
            [](SceneObject& o, const wb::PropertyValue& v) { o.mesh = std::get<std::string>(v); },
            {.category = "Rendering",
             .tooltip = "Drop a .mesh asset from the Project panel here",
             .fileFilters = {{"Meshes", {"*.mesh"}}, {"All files", {}}},
             .acceptDrop = [](const wb::DragEvent& e) -> std::optional<wb::PropertyValue> {
                 const std::optional<std::string_view> asset = e.data.text(kAssetFormat);
                 if (!asset || !asset->ends_with(".mesh")) return std::nullopt;
                 return wb::PropertyValue(std::string(*asset));
             }})
        .property(
            "curve", wb::PropertyType::Custom,
            [](const SceneObject& o) { return wb::PropertyValue(wb::PropertyCustom{std::any(o.curve)}); },
            [](SceneObject& o, const wb::PropertyValue& v) { o.curve = curveOf(v); },
            {.category = "Rendering",
             .equals = [](const std::any& a, const std::any& b) {
                 const auto* x = std::any_cast<Curve>(&a);
                 const auto* y = std::any_cast<Curve>(&b);
                 return x && y && *x == *y;
             }})
        .editor("curve")
        .object("light", &SceneObject::light, light, {.category = "Lighting"})
        .array("lights", &SceneObject::lights, light, {.category = "Lighting"});
    return obj;
}

// The names that dates and the calendar use in French.
wb::DateNames frenchDateNames() {
    wb::DateNames names;
    names.months = {"janvier", "f\u00e9vrier", "mars", "avril", "mai", "juin",
                    "juillet", "ao\u00fbt", "septembre", "octobre", "novembre", "d\u00e9cembre"};
    names.monthsShort = {"janv.", "f\u00e9vr.", "mars", "avr.", "mai", "juin",
                         "juil.", "ao\u00fbt", "sept.", "oct.", "nov.", "d\u00e9c."};
    names.weekdays = {"lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi", "dimanche"};
    names.weekdaysShort = {"lun.", "mar.", "mer.", "jeu.", "ven.", "sam.", "dim."};
    return names;
}

}  // namespace

int main(int, char*[]) try {
    // The scene's objects, by Hierarchy item. They outlive the App and the undo stack (the
    // inspector's bound sets and undo entries point at them); an object New made stays allocated
    // after Undo removes its item.
    std::vector<std::unique_ptr<SceneObject>> sceneObjects;
    std::map<wb::ItemKey, SceneObject*> objectOf;
    // Outlives the App: the Undo and Redo commands' handlers reach it until the Context goes.
    wb::UndoStack history;
    const char* smokeEnv = SDL_getenv("WIDGETBOX_APP_SMOKE_ITERATIONS");
    const bool smoke = smokeEnv && *smokeEnv;

    wb::App app{"Editor shell", {1100, 720}};
    wb::Context& ctx = app.context();
    wb::Window& win = app.window();
#if WB_SDL3_HAS_TEXT
    // The system's emoji font, where there is one that apps can read, so that an emoji typed or pasted
    // anywhere shows in colour. The smoke run goes without, to be the same on every machine.
    if (wb::text::FontSystem* fonts = wb::text::installed(ctx); fonts && !smoke) wb::text::addSystemEmoji(*fonts);
#endif
    // Each built-in theme with the shell's own rules: Notes' bookmarks in the primary colour, and
    // the status line in grey.
    auto shellTheme = [](const std::shared_ptr<const wb::Theme>& base) -> std::shared_ptr<const wb::Theme> {
        auto t = std::make_shared<wb::Theme>(*base);
        t->rule({"GutterMarker", "bookmark"}, {.foreground = t->tokens().palette.primary});
        t->rule({"Label", "muted"}, {.foreground = t->tokens().palette.textMuted});
        return t;
    };
    const std::shared_ptr<const wb::Theme> darkTheme = shellTheme(wb::themes::dark()),
                                           lightTheme = shellTheme(wb::themes::light()),
                                           editorDarkTheme = shellTheme(wb::themes::editorDark()),
                                           editorLightTheme = shellTheme(wb::themes::editorLight());
    ctx.setTheme(editorDarkTheme);

    // Commands: menus, the toolbar and shortcuts all show and trigger these.
    wb::CommandRegistry& reg = ctx.commands();
    auto key = [](const char* text) { return wb::Shortcut::parse(text); };
    wb::Command& newCmd = reg.add("file.new", "&New", key("Primary+N"));
    wb::Command& openCmd = reg.add("file.open", "&Open...", key("Primary+O"));
    wb::Command& saveCmd = reg.add("file.save", "&Save", key("Primary+S"));
    wb::Command& saveAsCmd = reg.add("file.save-as", "Save &As...", key("Primary+Shift+S"));
    wb::Command& quitCmd = reg.add("file.quit", "&Quit", key("Primary+Q"));
    wb::Command& undoCmd = reg.add("edit.undo", "&Undo", key("Primary+Z"));
    wb::Command& redoCmd = reg.add("edit.redo", "&Redo", key("Primary+Shift+Z"));
    wb::Command& cutCmd = reg.add("edit.cut", "Cu&t", key("Primary+X"));
    wb::Command& copyCmd = reg.add("edit.copy", "&Copy", key("Primary+C"));
    wb::Command& pasteCmd = reg.add("edit.paste", "&Paste", key("Primary+V"));
    wb::Command& renameCmd = reg.add("edit.rename", "Re&name", key("F2"));
    wb::Command& toolbarCmd = reg.add("view.toolbar", "Show &Toolbar");
    toolbarCmd.setCheckable(true).setChecked(true);
    wb::Command& saveLayoutCmd = reg.add("view.layout.save", "Sa&ve Layout");
    wb::Command& loadLayoutCmd = reg.add("view.layout.load", "&Load Layout");
    wb::Command& resetLayoutCmd = reg.add("view.layout.reset", "&Reset Layout");

    struct ThemeChoice {
        const char* id;
        const char* label;
        std::shared_ptr<const wb::Theme> theme;
    };
    const ThemeChoice choices[] = {
        {"view.theme.dark", "&Dark", darkTheme},
        {"view.theme.light", "Lig&ht", lightTheme},
        {"view.theme.editor-dark", "&Editor Dark", editorDarkTheme},
        {"view.theme.editor-light", "Ed&itor Light", editorLightTheme},
    };
    std::vector<wb::Command*> themeCmds;
    for (const ThemeChoice& c : choices) {
        wb::Command& cmd = reg.add(c.id, c.label);
        cmd.setGroup("theme");
        cmd.onTriggered([&ctx, theme = c.theme] { ctx.setTheme(theme); });
        themeCmds.push_back(&cmd);
    }
    themeCmds[2]->setChecked(true);  // editor dark, set above

    // WidgetBox's own texts, numbers and dates in another language, while the shell runs. The date
    // names come first: setStrings makes the widgets that show take them.
    wb::Command& englishCmd = reg.add("view.language.en", "&English");
    wb::Command& frenchCmd = reg.add("view.language.fr", "&Fran\u00e7ais");
    englishCmd.setGroup("language");
    frenchCmd.setGroup("language");
    englishCmd.setChecked(true);
    englishCmd.onTriggered([&ctx] {
        wb::setDateNames({});
        ctx.setRegion({});
        ctx.setStrings({});
    });
    frenchCmd.onTriggered([&ctx, &win, &englishCmd] {
        const std::optional<std::string> file = wb::sdl3::readFile("fr.strings");
        if (!file) {
            wb::notify(win, "fr.strings could not be read.", {.kind = wb::ToastKind::Error});
            englishCmd.trigger();
            return;
        }
        wb::StringsParseResult french = wb::parseStrings(*file, "fr.strings");
        for (const wb::StringsDiagnostic& d : french.diagnostics)
            std::fprintf(stderr, "%s\n", d.format().c_str());
        wb::setDateNames(frenchDateNames());
        ctx.setRegion({.decimalSeparator = ",",
                       .groupSeparator = "\u202f",  // a narrow space that no line breaks at
                       .firstWeekday = 0,           // Monday
                       .dateFormat = "DD/MM/YYYY"});
        ctx.setStrings(std::move(french.strings));
    });

    // The whole shell from right to left and back, whatever the language: its texts stay English.
    wb::Command& rightToLeftCmd = reg.add("view.right-to-left", "Right-to-le&ft Layout");
    rightToLeftCmd.setCheckable(true).onTriggered([&ctx, &rightToLeftCmd] {
        ctx.setLayoutDirection(rightToLeftCmd.checked() ? wb::LayoutDirection::RightToLeft
                                                        : wb::LayoutDirection::LeftToRight);
    });

    // An edit command is for the window it was used in, the main one or a torn-off panel's. Code that
    // asks without one (the toolbar's refresh below) means the main one.
    auto editWindow = [&ctx, &win]() -> wb::Window& { return ctx.commandWindow() ? *ctx.commandWindow() : win; };
    // Undo and Redo go to the focused text field or TextEdit when it has something to undo or redo,
    // and otherwise to the scene: two commands that the undo stack drives, with its entries' names.
    wb::Command& sceneUndoCmd = reg.add("scene.undo", "&Undo");
    wb::Command& sceneRedoCmd = reg.add("scene.redo", "&Redo");
    const wb::UndoBinding undoBinding = wb::bindUndoCommands(history, sceneUndoCmd, sceneRedoCmd);
    undoCmd.setUpdater([editWindow, &sceneUndoCmd](wb::Command& c) {
        const bool text = editWindow().canPerformEdit(wb::EditAction::Undo);
        c.setLabel(text ? "&Undo" : sceneUndoCmd.label()).setEnabled(text || sceneUndoCmd.enabled());
    });
    redoCmd.setUpdater([editWindow, &sceneRedoCmd](wb::Command& c) {
        const bool text = editWindow().canPerformEdit(wb::EditAction::Redo);
        c.setLabel(text ? "&Redo" : sceneRedoCmd.label()).setEnabled(text || sceneRedoCmd.enabled());
    });
    undoCmd.onTriggered([editWindow, &sceneUndoCmd] {
        if (!editWindow().performEdit(wb::EditAction::Undo)) sceneUndoCmd.trigger();
    });
    redoCmd.onTriggered([editWindow, &sceneRedoCmd] {
        if (!editWindow().performEdit(wb::EditAction::Redo)) sceneRedoCmd.trigger();
    });
    // Cut, Copy and Paste are for that text alone.
    cutCmd.setUpdater([editWindow](wb::Command& c) { c.setEnabled(editWindow().canPerformEdit(wb::EditAction::Cut)); });
    copyCmd.setUpdater([editWindow](wb::Command& c) { c.setEnabled(editWindow().canPerformEdit(wb::EditAction::Copy)); });
    pasteCmd.setUpdater([editWindow](wb::Command& c) { c.setEnabled(editWindow().canPerformEdit(wb::EditAction::Paste)); });
    cutCmd.onTriggered([editWindow] { editWindow().performEdit(wb::EditAction::Cut); });
    copyCmd.onTriggered([editWindow] { editWindow().performEdit(wb::EditAction::Copy); });
    pasteCmd.onTriggered([editWindow] { editWindow().performEdit(wb::EditAction::Paste); });
    // Menus and shortcuts ask the updaters themselves. The toolbar's buttons show what the commands
    // last said, so these follow the scene at once, and the text in every frame.
    sceneUndoCmd.changed.connect([&undoCmd] { undoCmd.update(); });
    sceneRedoCmd.changed.connect([&redoCmd] { redoCmd.update(); });
    app.setUpdateHandler([&undoCmd, &redoCmd](double) {
        undoCmd.update();
        redoCmd.update();
    });

    // The page: menu bar, the toolbar row, the dock space, a status line.
    auto& page = win.root().add<wb::Column>();

    auto& bar = page.add<wb::MenuBar>();
    wb::Menu& fileMenu = bar.addMenu("&File");
    fileMenu.addCommand(newCmd);
    fileMenu.addCommand(openCmd);
    fileMenu.addCommand(saveCmd);
    fileMenu.addCommand(saveAsCmd);
    wb::Menu& recent = fileMenu.addSubmenu("&Recent");
    fileMenu.addSeparator();
    fileMenu.addCommand(quitCmd);
    wb::Menu& editMenu = bar.addMenu("&Edit");
    wb::MenuItem& undoItem = editMenu.addCommand(undoCmd);  // these are pressed by the smoke run
    wb::MenuItem& redoItem = editMenu.addCommand(redoCmd);
    editMenu.addSeparator();
    wb::MenuItem& cutItem = editMenu.addCommand(cutCmd);
    wb::MenuItem& copyItem = editMenu.addCommand(copyCmd);
    wb::MenuItem& pasteItem = editMenu.addCommand(pasteCmd);
    editMenu.addSeparator();
    wb::MenuItem& renameItem = editMenu.addCommand(renameCmd);
    wb::Menu& viewMenu = bar.addMenu("&View");
    viewMenu.addCommand(toolbarCmd);
    viewMenu.addSeparator();
    viewMenu.addCommand(saveLayoutCmd);
    viewMenu.addCommand(loadLayoutCmd);
    viewMenu.addCommand(resetLayoutCmd);
    viewMenu.addSeparator();
    for (wb::Command* c : themeCmds) viewMenu.addCommand(*c);
    viewMenu.addSeparator();
    wb::Menu& languageMenu = viewMenu.addSubmenu("Lan&guage");
    languageMenu.addCommand(englishCmd);
    languageMenu.addCommand(frenchCmd);
    viewMenu.addCommand(rightToLeftCmd);
    wb::Menu& windowMenu = bar.addMenu("&Window");

    // The toolbar in a narrow panel: what does not fit goes to its overflow menu.
    auto& toolRow = page.add<wb::Row>();
    auto& toolHost = toolRow.add<wb::Panel>();
    toolHost.layout().preferred.w = 190;
    toolHost.layout().maxSize.w = 190;
    auto& toolbar = toolHost.add<wb::Toolbar>();
    toolbar.addCommand(newCmd);
    toolbar.addCommand(openCmd);
    wb::ToolButton& saveButton = toolbar.addCommand(saveCmd);
    toolbar.addSeparator();
    // A click on these leaves the focus in the text that they are for.
    toolbar.addCommand(undoCmd).setFocusable(false);
    toolbar.addCommand(redoCmd).setFocusable(false);
    toolbarCmd.onTriggered([&toolHost, &toolbarCmd] { toolHost.setVisible(toolbarCmd.checked()); });

    // The dock space and Unity's default panels.
    auto& space = page.add<wb::DockSpace>();
    space.layout().stretch = 1;

    wb::DockPanel& scene = space.addPanel("scene", "Scene");
    scene.setClosable(false);
    auto& sceneView = scene.add<wb::Panel>();
    sceneView.setTag("frame");
    sceneView.layout().stretch = 1;
    sceneView.add<wb::Label>("Scene view");

    wb::DockPanel& game = space.addPanel("game", "Game", {"scene", wb::DockSide::Center});
    auto& gameView = game.add<wb::Panel>();
    gameView.setTag("frame");
    gameView.layout().stretch = 1;
    gameView.add<wb::Label>("Game view");

    // Notes, tabbed with Scene and Game: an editable TextEdit, wrapped, with its find bar
    // (Primary+F; Primary+H adds the replace row) and the Layer 2e-2 hooks: line numbers, a
    // bookmarks gutter (a press toggles a marker of class "bookmark", coloured by the shell's
    // GutterMarker.bookmark rule), folding by indentation and a highlight with the tooltip "Task
    // marker" on every TODO, coloured by the span class "todo". The folds and the TODO marks are
    // refreshed 0.3 s after the last edit.
    wb::DockPanel& notes = space.addPanel("notes", "Notes", {"scene", wb::DockSide::Center});
    auto& notesEdit = notes.add<wb::TextEdit>();
    notesEdit.setAccessibleName("Notes");
    notesEdit.setWrapMode(wb::WrapMode::Viewport)
        .setPlaceholder("Notes: Primary+F finds, Primary+H replaces, Alt+click adds a caret")
        .setLineNumbers(true)
        .addGutter("bookmarks", 12);
    notesEdit.layout().stretch = 1;
    notesEdit.onGutterPressed([&notesEdit](std::string_view gutter, std::size_t line,
                                           const wb::PointerEvent& e) {
        if (gutter != "bookmarks" || e.button != 0) return;
        if (notesEdit.gutterMarker(gutter, line))
            notesEdit.setGutterMarker(gutter, line, std::nullopt);
        else
            notesEdit.setGutterMarker(gutter, line, wb::GutterMarker{.cls = "bookmark", .icon = std::nullopt, .text = {}, .tooltip = "Bookmark"});
    });
    const wb::DecorationLayerId todoLayer = notesEdit.decorationLayer("todo");
    const wb::SpanLayerId todoSpans = notesEdit.spanLayer("todo");
    const std::uint16_t todoClass = notesEdit.spanClass("todo");
    notesEdit.setSpanStyle("todo", wb::TextSpanStyle{.foreground = wb::Color{0xF0, 0xA0, 0x30, 0xFF}});
    // The folds by indentation, and each TODO's highlight and span (O(lines): notes are short).
    auto refreshNotes = [&notesEdit, todoLayer, todoSpans, todoClass] {
        const wb::TextDocument& doc = notesEdit.document();
        notesEdit.setFoldRegions(wb::indentFoldRegions(doc, notesEdit.tabWidth()));
        notesEdit.clearSpans(todoSpans);
        std::vector<wb::TextDecoration> todos;
        std::string text;
        for (std::size_t line = 0; line < doc.lineCount(); ++line) {
            doc.lineText(line, text);
            std::vector<wb::TextSpan> spans;
            for (std::size_t at = text.find("TODO"); at != std::string::npos; at = text.find("TODO", at + 4)) {
                todos.push_back({{{line, at}, {line, at + 4}}, "highlight", wb::DecorationKind::Highlight,
                                 "Task marker"});
                spans.push_back({static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(at + 4), todoClass});
            }
            if (!spans.empty()) notesEdit.setLineSpans(todoSpans, line, spans);
        }
        notesEdit.setDecorations(todoLayer, std::move(todos));
    };
    // Declared after `app`, whose Context it runs on, so it is destroyed before that Context (a
    // Timer must not outlive its Context). The onEdited handler's reference to it relies on the
    // same order: the run loop has returned before this scope ends, so no edit reaches the
    // handler once the Timer is gone.
    wb::Timer notesTimer(ctx);
    notesEdit.onEdited([&notesTimer, refreshNotes] { notesTimer.start(0.3, refreshNotes); });

#if WB_HAVE_CODE
    // Script, tabbed with Notes (Layer 2f-1): a Lua TextEdit made a code editor by
    // widgetbox::code's CodeEditor (highlighting, auto-indent, pairing, line commands, line
    // numbers, folding, the diagnostics gutter, the code font) with the host's EngineApiService:
    // "Engine." offers the API as snippets, the pointer resting on a member shows its signature,
    // typing its arguments shows the signature hint, F12 (or Primary+click) jumps to its name in
    // the Engine table's line, and an unknown member is marked 0.3 s after the last edit.
    wb::DockPanel& script = space.addPanel("script", "Script", {"scene", wb::DockSide::Center});
    auto& scriptEdit = script.add<wb::TextEdit>(
        "-- main.lua: the game's entry script (Engine API: spawn, destroy, find, log)\n"
        "local Engine = { spawn = spawn, destroy = destroy, find = find, log = log }\n"
        "\n"
        "function update(dt)\n"
        "    local hero = Engine.find(\"hero\")\n"
        "    if hero then\n"
        "        Engine.log(\"tick\")\n"
        "    end\n"
        "end\n");
    scriptEdit.setAccessibleName("Script");
    scriptEdit.layout().stretch = 1;
    auto engineApi = std::make_shared<EngineApiService>(ctx);
    wb::code::CodeEditor scriptCode(
        scriptEdit, wb::code::CodeOptions{.uri = "file:///shell/main.lua", .lexer = wb::code::luaLexer()});
    scriptCode.addService(engineApi);
#endif

    wb::DockPanel& hierarchy =
        space.addPanel("hierarchy", "Hierarchy", {"scene", wb::DockSide::Left, 0.2f});
    hierarchy.layout().minSize.w = 120;
    auto store = std::make_shared<HierarchyModel>();
    // Adds an object and its Hierarchy item.
    auto addObject = [&](wb::ItemKey parent, std::string name) -> SceneObject& {
        auto o = std::make_unique<SceneObject>();
        o->name = std::move(name);
        o->key = store->add(parent, o->name);
        objectOf[o->key] = o.get();
        sceneObjects.push_back(std::move(o));
        return *sceneObjects.back();
    };
    const wb::ItemKey sceneRoot = addObject(wb::kRootItem, "SampleScene").key;
    SceneObject& mainCamera = addObject(sceneRoot, "Main Camera");
    mainCamera.position = {2, 1, 0};
    mainCamera.tags = {"camera", "main"};
    SceneObject& sun = addObject(sceneRoot, "Directional Light");
    sun.rotation = 50;
    sun.flags = kStatic;
    sun.light = {1.5f, {1, 0.96f, 0.84f, 1}, true};
    sun.description = "The key light";
    SceneObject& playerObject = addObject(sceneRoot, "Player");
    playerObject.layer = Layer::Player;
    playerObject.position = {0, 0.5f, 0};
    playerObject.rotation = 15;
    playerObject.tint = {0.85f, 0.55f, 0.3f, 1};
    playerObject.flags = kStatic | kNavigation;
    playerObject.tags = {"player", "hero"};
    playerObject.mesh = "/project/meshes/hero.mesh";
    playerObject.lights = {Light{0.8f, {0.4f, 0.6f, 1, 1}, false}};
    const wb::ItemKey player = playerObject.key;
    addObject(player, "Model").mesh = "/project/meshes/hero.mesh";
    addObject(player, "Weapon").mesh = "/project/meshes/crate.mesh";
    auto& tree = hierarchy.add<wb::TreeView>();
    tree.setModel(store);
    tree.setSelectionMode(wb::SelectionMode::Multi).setEditable(true);
    tree.setAccessibleName("Hierarchy");
    tree.layout().stretch = 1;
    tree.expand(sceneRoot);

    wb::DockPanel& inspector =
        space.addPanel("inspector", "Inspector", {"", wb::DockSide::Right, 0.25f});
    inspector.layout().minSize.w = 140;
    inspector.setDetachable(true);
    auto& inspectorBody = inspector.add<wb::Column>();
    inspectorBody.setSpacing(6).setPadding({6, 6, 6, 6});
    inspectorBody.add<wb::Label>("Name (right-click for its context menu)");
    auto& field = inspectorBody.add<wb::TextField>();
    field.setPlaceholder("Alt+V opens the View menu (not on Apple)");
    auto& layoutInfo = inspectorBody.add<wb::Label>("");
    layoutInfo.setWrap(true);

    // The inspector: a property grid of the objects selected in the Hierarchy (bound below,
    // once the undo stack and the file system are set).
    auto& grid = inspectorBody.add<wb::PropertyGrid>();
    grid.layout().stretch = 1;
    grid.setEditor("curve", curveEditor());
    grid.setEditor("switch", switchEditor());
    grid.setEditor("date", dateEditor());

    wb::DockPanel& project =
        space.addPanel("project", "Project", {"scene", wb::DockSide::Bottom, 0.3f});
    project.setDetachable(true);
    // The assets, by path below /project; a drag carries the path as kAssetFormat text.
    std::vector<std::string> assetNames;
    for (const std::string& a : kAssets) assetNames.push_back(a.substr(std::string("/project/").size()));
    auto& assets = project.add<wb::ListView>();
    assets.setModel(std::make_shared<wb::StringListModel>(std::move(assetNames)));
    assets.setDragEnabled(true);
    assets.setAccessibleName("Assets");
    assets.layout().stretch = 1;
    assets.onDragStarting([](const std::vector<wb::ItemKey>& keys, wb::DragData& data, wb::DragOptions&) {
        if (!keys.empty() && keys.front() < kAssets.size()) data.setText(std::string(kAssetFormat), kAssets[keys.front()]);
    });

    wb::DockPanel& console =
        space.addPanel("console", "Console", {"project", wb::DockSide::Center});
    console.setDetachable(true);
    // The log: a read-only TextEdit that keeps the newest 10 000 lines, wrapped to the panel.
    auto& log = console.add<wb::TextEdit>();
    log.setReadOnly(true).setLineLimit(10000).setWrapMode(wb::WrapMode::Viewport);
    log.setAccessibleName("Log");
    log.layout().stretch = 1;
    log.appendText("Ready");
    scene.activate();

    auto& statusLine = page.add<wb::Row>();
    auto& status = statusLine.add<wb::Label>("Ready");
    status.setTag("muted");
    status.layout().stretch = 1;
    // Each message is the status line's text and the Console's newest line (no line break after
    // it, so the last line is the newest message).
    auto say = [&status, &log](const std::string& text) {
        status.setText(text);
        log.appendText(log.document().length() > 0 ? "\n" + text : text);
    };

#if WB_SHELL_HAS_LSP
    // Script's language server (Layer 2f-2), when WB_SHELL_LSP names its program (and
    // WB_SHELL_LSP_ARGS its options, split on spaces): an LspClient started through the App's
    // process launcher for the Lua document, in the workspace root WB_SHELL_LSP_ROOT (created
    // when missing), added as a second service above EngineApiService (priority 10). The end of
    // the status line shows its state, or why it failed; "Restart Language Server" in Script's
    // context menu replaces it with a new one. At exit it is shut down before the App goes.
    const char* lspProgramEnv = SDL_getenv("WB_SHELL_LSP");
    const std::string lspProgram = lspProgramEnv ? lspProgramEnv : "";
    const char* lspArgsEnv = SDL_getenv("WB_SHELL_LSP_ARGS");
    const std::vector<std::string> lspArgs = splitOnSpaces(lspArgsEnv ? lspArgsEnv : "");
    const std::string lspRoot = WB_SHELL_LSP_ROOT;
    const std::shared_ptr<wb::ProcessLauncher> launcher = app.processLauncher();
    std::shared_ptr<wb::code::LspClient> scriptLsp;
    wb::Label* lspStatus = nullptr;
    std::function<void()> startScriptLsp;
    wb::Command* restartLspCmd = nullptr;
    if (!lspProgram.empty()) {
        if (!SDL_CreateDirectory(lspRoot.c_str()))
            say("Could not create the language server's root " + lspRoot + ": " + SDL_GetError());
        lspStatus = &statusLine.add<wb::Label>(lspStatusText(wb::code::LspState::Starting, ""));
        lspStatus->setTag("muted");
        scriptCode.setUri(wb::code::pathToUri(lspRoot + "/main.lua"));
        startScriptLsp = [&ctx, &scriptCode, &scriptLsp, &launcher, &lspProgram, &lspArgs, &lspRoot, lspStatus] {
            wb::code::LspServerConfig config;
            config.name = "Script language server";
            config.command.push_back(lspProgram);
            config.command.insert(config.command.end(), lspArgs.begin(), lspArgs.end());
            config.languageIds = {"lua"};
            config.rootPath = lspRoot;
            scriptLsp = wb::code::LspClient::start(ctx, *launcher, std::move(config));
            lspStatus->setText(lspStatusText(scriptLsp->state(), scriptLsp->failure()));
            // The handler belongs to the client (its signal), so it never outlives it.
            wb::code::LspClient* client = scriptLsp.get();
            client->onStateChanged([client, lspStatus](wb::code::LspState state) {
                lspStatus->setText(lspStatusText(state, client->failure()));
            });
            scriptCode.addService(scriptLsp, 10);
        };
        startScriptLsp();
        // The CodeEditor holds its services: the old client leaves it first, then goes (its
        // destructor stops its server and reaps it), and a new one takes its place.
        restartLspCmd = &reg.add("script.lsp.restart", "Restart &Language Server");
        restartLspCmd->onTriggered([&scriptCode, &scriptLsp, &startScriptLsp, &say] {
            if (scriptLsp) {
                scriptCode.removeService(*scriptLsp);
                scriptLsp.reset();
            }
            startScriptLsp();
            say("Restarted the language server");
        });
        scriptEdit.onContextMenuOpening([restartLspCmd](wb::Menu& menu, wb::TextPosition) {
            menu.addSeparator();
            menu.addCommand(*restartLspCmd);
        });
    }
    // Asks the server to shut down and runs the loop until it exited (or failed), at most
    // `seconds` of wall time; true when it stopped (or there is none).
    auto stopScriptLsp = [&ctx, &scriptLsp](double seconds) {
        if (!scriptLsp) return true;
        scriptLsp->shutdown();
        const std::uint64_t until = SDL_GetTicks() + static_cast<std::uint64_t>(seconds * 1000);
        while (scriptLsp->state() != wb::code::LspState::Stopped &&
               scriptLsp->state() != wb::code::LspState::Failed && SDL_GetTicks() < until) {
            ctx.update(0.01);
            SDL_Delay(5);
        }
        return scriptLsp->state() == wb::code::LspState::Stopped;
    };
#endif

    // The Window menu: a checkable item per panel. Scene cannot be closed.
    struct PanelCommand {
        wb::DockPanel* panel;
        wb::Command* cmd;
    };
    std::vector<PanelCommand> panelCmds;
    for (wb::DockPanel* p : space.panels()) {
        wb::Command& cmd = reg.add("window." + p->id(), p->title());
        cmd.setCheckable(true).setChecked(true).setEnabled(p->closable());
        windowMenu.addCommand(cmd);
        panelCmds.push_back({p, &cmd});
    }
    auto syncWindowMenu = [&panelCmds] {
        for (const PanelCommand& pc : panelCmds) {
            pc.cmd->setChecked(pc.panel->isOpen());
            pc.cmd->setEnabled(pc.panel->closable() || !pc.panel->isOpen());
        }
    };
    for (const PanelCommand& pc : panelCmds) {
        wb::DockPanel* p = pc.panel;
        pc.cmd->onTriggered([&space, &syncWindowMenu, p, cmd = pc.cmd] {
            if (cmd->checked())
                space.showPanel(*p);
            else
                space.closePanel(*p);
            syncWindowMenu();
        });
        p->onClosed(syncWindowMenu).onOpened(syncWindowMenu);
    }
    // Dock To... for the active panel: the pick mode (move into any window, click a target).
    wb::Command& dockToCmd = reg.add("window.dock-to", "&Dock To...");
    dockToCmd.onTriggered([&space] {
        if (wb::DockPanel* p = space.activePanel()) space.beginDockTo(*p);
    });
    windowMenu.addSeparator();
    windowMenu.addCommand(dockToCmd);
    space.onLayoutChanged([&] {
        syncWindowMenu();
        const wb::DockPanel* m = space.maximized();
        const std::string max = m ? ", " + m->title() + " maximised" : "";
        layoutInfo.setText("Layout: " + std::to_string(space.frames().size()) +
                           " floating frame(s)" + max);
    });

    // Layouts: the starting one (Reset), and the saved text (a file, or in memory for the smoke
    // run, which must not write the user's preferences).
    const std::string defaultLayout = space.saveLayout();
    std::string savedLayout;
    saveLayoutCmd.onTriggered([&] {
        savedLayout = space.saveLayout();
        if (smoke) return;
        const std::string path = layoutPath();
        if (!path.empty() && SDL_SaveFile(path.c_str(), savedLayout.data(), savedLayout.size()))
            wb::notify(win, "Layout saved to " + path + ".", {.kind = wb::ToastKind::Success});
        else
            wb::notify(win, "The layout could not be saved.", {.kind = wb::ToastKind::Error});
    });
    loadLayoutCmd.onTriggered([&] {
        std::optional<std::string> text;
        if (smoke) {
            if (!savedLayout.empty()) text = savedLayout;
        } else if (const std::string path = layoutPath(); !path.empty()) {
            text = loadText(path);
        }
        if (!text) {
            wb::notify(win, "No saved layout.", {.kind = wb::ToastKind::Info});
            return;
        }
        std::vector<wb::DockParseError> errors;
        if (space.restoreLayout(*text, &errors)) {
            say("Layout loaded");
        } else {
            const std::string first =
                errors.empty() ? std::string("unreadable")
                               : "line " + std::to_string(errors.front().line) + ": " +
                                     errors.front().message;
            wb::notify(win, "The saved layout was refused (" + first + ").",
                       {.kind = wb::ToastKind::Error});
        }
    });
    resetLayoutCmd.onTriggered([&] {
        space.restoreLayout(defaultLayout);
        say("Layout reset");
    });

    // The text field's context menu (right click, the Menu key or Shift+F10 on it).
    auto& fieldMenu = win.overlay().add<wb::Menu>();
    fieldMenu.addCommand(undoCmd);
    fieldMenu.addCommand(redoCmd);
    fieldMenu.addSeparator();
    fieldMenu.addCommand(cutCmd);
    fieldMenu.addCommand(copyCmd);
    wb::MenuItem& fieldPasteItem = fieldMenu.addCommand(pasteCmd);
    fieldMenu.addSeparator();
    fieldMenu.addAction("Select &All", [&field] { field.selectAll(); });
    fieldMenu.addAction("C&lear", [&field] { field.setText(""); });
    field.setContextMenu(&fieldMenu);

    // Objects: New adds one to the Hierarchy through the undo stack.
    std::vector<wb::ItemKey> objects;
    int nextObject = 1;
    newCmd.onTriggered([&] {
        std::string name = "GameObject " + std::to_string(nextObject++);
        sceneObjects.push_back(std::make_unique<SceneObject>());
        SceneObject* obj = sceneObjects.back().get();
        obj->name = name;
        history.push(
            "New " + name,
            [&objects, &objectOf, store, sceneRoot, obj] {
                obj->key = store->add(sceneRoot, obj->name);
                objectOf[obj->key] = obj;
                objects.push_back(obj->key);
            },
            [&objects, &objectOf, store] {
                objectOf.erase(objects.back());
                store->remove(objects.back());
                objects.pop_back();
            });
        say("Created " + name);
    });
    // Open... and Save As...: WidgetBox's file dialog over the desktop file system. The smoke run
    // swaps in an in-memory project, so it never lists the user's folders. The example reads and
    // writes no scenes: a toast names the chosen path.
    std::shared_ptr<wb::FileSystem> files;
    if (smoke) {
        auto memory = std::make_shared<wb::MemoryFileSystem>();
        memory->addFile("/project/scenes/main.scene", 4096)
            .addFile("/project/scenes/level2.scene", 8192)
            .addFile("/project/textures/stone.png", 65536)
            .addFile("/project/readme.txt", 120)
            .addFile("/project/meshes/crate.mesh", 2048)
            .addFile("/project/meshes/hero.mesh", 32768)
            .addFile("/project/meshes/rock.mesh", 16384)
            .setPlaces({{"Project", "/project"}});
        files = memory;
    } else {
        files = app.fileSystem();
    }
    std::string sceneFolder = smoke ? "/project" : "";  // empty: the first place (home)
    std::optional<wb::FileDialogResult> lastFileResult;  // read by the smoke run
    std::string lastToast;                               // read by the smoke run
    auto toast = [&win, &lastToast](std::string text, wb::ToastKind kind) {
        lastToast = text;
        wb::notify(win, std::move(text), {.kind = kind});
    };
    auto showFileDialog = [&](wb::FileDialogMode mode) {
        const bool save = mode == wb::FileDialogMode::Save;
        wb::FileDialogOptions options;
        options.title = save ? "Save Scene As" : "Open Scene";
        options.mode = mode;
        options.startDirectory = sceneFolder;
        options.filters = {{"Scenes", {"*.scene"}}, {"All files", {}}};
        if (save) {
            options.defaultName = "Untitled";
            options.defaultExtension = ".scene";
        }
        return wb::openFileDialog(
            win, files, std::move(options),
            [&lastFileResult, &sceneFolder, &toast, &say, save](const wb::FileDialogResult& r) {
                lastFileResult = r;
                if (!r.accepted || r.paths.empty()) {
                    say(save ? "Save As cancelled" : "Open cancelled");
                    return;
                }
                sceneFolder = r.directory;
                toast((save ? "Saved as " : "Opened ") + r.paths.front() + " (pretend).",
                      wb::ToastKind::Info);
            });
    };
    // The inspector edits the objects selected in the Hierarchy (in view order), through the
    // shell's undo stack; its Mesh field browses the same file system as Open.... Renaming an
    // object renames its Hierarchy item. Each committed edit is named on the status line.
    // The naming rule the Name field and Rename share: why `name` cannot be given to the
    // objects `renamed` (empty, one name for several objects, or another object's), else nullopt.
    auto nameProblem = [&objectOf](std::string_view name,
                                   const std::vector<SceneObject*>& renamed) -> std::optional<std::string> {
        if (name.find_first_not_of(' ') == std::string_view::npos) return std::string("A name cannot be empty");
        if (renamed.size() > 1) return std::string("Several objects cannot share one name");
        for (const auto& [item, o] : objectOf)
            if (o->name == name && std::ranges::find(renamed, o) == renamed.end())
                return "Another object is named " + std::string(name);
        return std::nullopt;
    };
    std::vector<SceneObject*> inspected;  // what the inspector shows (inspect keeps it)
    const wb::PropertyClass<SceneObject> sceneClass = sceneObjectClass(
        [store](SceneObject& o) { store->setText(o.key, o.name); },
        [&nameProblem, &inspected](const std::string& name) { return nameProblem(name, inspected); });
    auto inspect = [&] {
        std::vector<SceneObject*> selected;
        for (std::size_t i = 0; i < tree.count(); ++i)
            if (const std::optional<wb::ItemKey> k = tree.keyOfIndex(i); k && tree.isSelected(*k))
                if (const auto it = objectOf.find(*k); it != objectOf.end()) selected.push_back(it->second);
        inspected = selected;
        renameCmd.setEnabled(selected.size() == 1);
        grid.setProperties(sceneClass.bind(std::move(selected)));
    };
    // Rename (F2) edits the one inspected object's name in the Hierarchy, brought to the front if it
    // is closed or behind another tab. The model takes a name the naming rule allows, as one undo
    // entry; for any other the editor stays open and shows the reason.
    renameCmd.onTriggered([&] {
        if (inspected.size() != 1) return;
        space.showPanel(hierarchy);
        tree.beginEdit(inspected.front()->key);
    });
    tree.editStarted.connect([](wb::ItemKey, std::size_t, wb::TextField& editor) { editor.setMaxLength(64); });
    auto renameObject = [&history, &say, &grid, store](SceneObject& obj, const std::string& name) {
        auto setName = [&grid, store, o = &obj](std::string n) {
            return [&grid, store, o, n] {
                o->name = n;
                store->setText(o->key, n);
                grid.refresh();
            };
        };
        const std::string old = obj.name;
        history.push("Rename " + old, setName(name), setName(old));
        say("Renamed " + old + " to " + name);
    };
    store->rename = [&](wb::ItemKey item, const std::string& name) -> std::optional<std::string> {
        SceneObject* obj = objectOf.at(item);
        if (std::optional<std::string> problem = nameProblem(name, {obj})) return problem;
        if (name != obj->name) renameObject(*obj, name);  // a screen reader may give the same one
        return std::nullopt;
    };
    grid.setUndoStack(&history);
    grid.setFileSystem(files);
    grid.onEditEnded([&say](const wb::PropertyEdit& e, bool committed) {
        if (committed) say(e.label);
    });
    tree.onSelectionChanged(inspect);
    inspect();

    openCmd.onTriggered([&showFileDialog] { showFileDialog(wb::FileDialogMode::Open); });
    saveAsCmd.onTriggered([&showFileDialog] { showFileDialog(wb::FileDialogMode::Save); });
    for (const char* name : {"scene.level", "player.prefab", "materials.wbtheme"})
        recent.addAction(name, [&win, file = std::string(name)] {
            wb::notify(win, "Opened " + file + " (pretend).", {.kind = wb::ToastKind::Info});
        });
    saveCmd.onTriggered([&win, &history, &say] {
        history.setClean();
        say("Saved");
        wb::notify(win, "Saved.", {.kind = wb::ToastKind::Success});
    });
    quitCmd.onTriggered([&app, &win] {
        // Cancel is the default: Enter keeps the editor open.
        wb::confirm(win, "Quit", "Quit the editor shell?", [&app](bool quit) {
            if (quit) app.quit();
        }, "Quit", "Cancel", wb::ConfirmDefault::No);
    });

    // The smoke test (WIDGETBOX_APP_SMOKE_ITERATIONS) works the example as a user would, with a
    // wb::TestDriver, before its headless frames, where the wiring matters: Alt+V with the text field
    // focused, a right press on the field, the Edit menu's Undo, Redo, Cut, Copy and Paste on the
    // field's text and on the scene, Undo and Redo in the toolbar's overflow menu on the field's, a drag of a dock splitter handle and a click on the
    // Save tool button; then New twice, Undo, Redo, the toolbar toggle and a theme through the
    // commands. Then docking by real input: Console's tab onto the Scene stack's centre,
    // Inspector onto the Project stack's left zone, Game floated over the menu bar, its frame
    // moved by its strip and Game docked back onto the Scene stack's bar, a tab double-clicked
    // twice, Escape in the middle of a drag; the Window menu; Save, Reset and Load Layout; OS
    // windows (Inspector torn off, Undo in its window, dragged back from its window, torn off again, the layout saved,
    // its window closed, the layout loaded, Dock To..., Escape in a tear-off drag; the layout stays
    // in memory); the toolbar's overflow menu from the keyboard. Then, with the layout reset, the
    // inspector by real input: Player clicked in the Hierarchy, its Rotation label dragged (one
    // undo entry) and Primary+Z, a name typed into Name, Main Camera's name refused there and
    // Escape, the Active Switch pressed and Undo, a date typed into Shown from and Undo, Rename
    // by F2 in the Hierarchy's row (Main Camera's name and an empty one refused with their reasons,
    // then a new name, and Undo) and by the Edit menu with the Hierarchy closed, Main Camera
    // added by Primary+click (the mixed Position X) and 5 typed into X, Tags' + clicked and
    // element 2's grip dragged above element 0, the Tint popup's colour area pressed and the edit
    // cancelled with Escape, Mesh's ... button and a double click on a .mesh file, an asset
    // dragged from the Project list onto Mesh, "light" typed into the search field and cleared,
    // and the Transform category collapsed and kept so for Directional Light. Then the file
    // dialogs: Open... into a folder
    // and onto a file, Save As... with a typed name, Open... cancelled with Escape, and the
    // dialog resized by its corner (the dialogs and Mesh's browse over the in-memory file
    // system). Then the TextEdits by real input: Notes' tab clicked, text typed, Enter, Primary+Z,
    // a second caret by Alt+click, the find bar (Primary+F, a typed pattern, Enter, Escape), then
    // View > Language: French with the bar open, and English again; View > Right-to-left
    // Layout and back; the
    // Console's tab clicked, Primary+End and Primary+C with nothing selected (the clipboard of the
    // offscreen platform holds the newest message and its line break). Between them, Notes'
    // hooks: an outline typed, a bookmark by a press on its gutter, a fold arrow pressed and
    // Primary+Shift+] to unfold, the TODO tooltip after resting 0.6 s, the context menu by a
    // right press; Script (built with widgetbox::code): a click past line 3's end, Engine.sp
    // typed (the completion list shows spawn), Enter (the snippet), "hero", 1 and 2 typed into
    // its stops with Tab, Enter and Engine.bogus() (the frames run until the gutter's warning
    // marker shows, at most 5 s of App time), Alt+Up, Primary+/, F12 on Engine.find and the
    // pointer resting on Engine.spawn (its hover card); and the inspector's Description: a second
    // line and Primary+Enter (one undo entry), a click on the Hierarchy, then Primary+Z through
    // the shell's undo stack. Last Quit (the confirmation dialog stays open for the frames). A
    // failed check returns 1, and so does a step a user could not do (TestDriverError, caught at
    // the end of main). With WB_SHELL_LSP (the LSP smoke test, the fake language server)
    // Script runs the language server's steps instead of the Engine API's (see there), and the
    // client must have stopped cleanly after the frames.
    //
    // On purpose, the menu items' commands (View, Window, the layout commands, Quit) run through
    // Command::trigger() rather than menu input: a menu item and its command share one path, and
    // the menu wiring is covered by Alt+V and the context menu above. The pointer positions
    // assume the default 1100 x 720 window and the editor density; each step's failure message
    // names it.
    if (smoke) {
        bool ok = true;
        auto check = [&ok](bool pass, const char* what) {
            if (!pass) std::fprintf(stderr, "editor_shell smoke: %s\n", what);
            ok = ok && pass;
        };
        wb::TestDriver ui(win);
        auto stackOf = [](const wb::DockPanel& p) {
            return dynamic_cast<wb::DockStack*>(p.parent());
        };
        // A point on the empty part of a stack's tab strip (after its last tab).
        auto stripSpot = [](const wb::DockStack& s) {
            const wb::Rect strip = s.bar().stripRect();
            const wb::Rect last = s.bar().tabRect(s.bar().count() - 1);
            const float right = last.x + last.w;
            return wb::Vec2{right + (strip.x + strip.w - right) / 2, strip.y + strip.h / 2};
        };
        ui.wait(0);

        // Alt+V with the text field focused opens View from the keyboard (mnemonics are off in
        // Apple modifier mode, so there it must not open); Escape closes it and focus returns.
        field.focus();
        ui.key(wb::Key::V, {.alt = true});
        if (ctx.appleModifiers())
            check(!viewMenu.isOpen(), "Alt+V opened the View menu in Apple modifier mode");
        else
            check(viewMenu.isOpen(),
                  "Alt+V with the text field focused did not open the View menu");
        ui.key(wb::Key::Escape);
        check(!viewMenu.isOpen() && field.hasFocus(),
              "Escape did not close View back to the field");

        // A right press on the field opens its context menu.
        ui.rightClick(field);
        check(fieldMenu.isOpen(), "a right press on the text field did not open its context menu");
        ui.key(wb::Key::Escape);
        check(!fieldMenu.isOpen(), "Escape did not close the context menu");

        // The Edit menu works on the text field that has the focus, and on the scene without one.
        // The keys do the same once: the field takes them, and the commands don't run as well.
        {
            auto clipboard = [&ctx] { return ctx.platform() ? ctx.platform()->clipboardText() : std::string(); };
            auto edit = [&](wb::MenuItem& item) {
                ui.click(ui.find("Edit"));
                ui.click(item);
            };
            const std::size_t atStart = history.index(), objectsBefore = objects.size();
            newCmd.trigger();
            if (ctx.platform()) ctx.platform()->setClipboardText("Ada");
            field.focus();
            ui.type("Hi ");
            ui.click(ui.find("Edit"));
            check(editMenu.isOpen() && undoItem.enabled() && !redoItem.enabled() && pasteItem.enabled() &&
                      !cutItem.enabled() && !copyItem.enabled(),
                  "Edit does not offer Undo and Paste alone for a name field without a selection");
            check(undoItem.text() == "Undo", "Edit names the scene's entry in Undo while the field's text is undone");
            ui.click(pasteItem);
            check(field.text() == "Hi Ada" && field.hasFocus(), "Edit > Paste did not paste into the name field");
            edit(undoItem);
            check(field.text() == "Hi " && history.index() == atStart + 1,
                  "Edit > Undo did not undo the paste in the name field alone");
            edit(redoItem);
            check(field.text() == "Hi Ada" && history.index() == atStart + 1,
                  "Edit > Redo did not bring the paste back in the name field");
            ui.shortcut("Primary+V");
            check(field.text() == "Hi AdaAda", "Primary+V in the name field did not paste once");
            ui.shortcut("Primary+Z");
            check(field.text() == "Hi Ada" && history.index() == atStart + 1,
                  "Primary+Z in the name field did not undo once, or reached the scene");
            ui.shortcut("Primary+A");
            edit(copyItem);
            check(clipboard() == "Hi Ada" && field.text() == "Hi Ada", "Edit > Copy did not copy the name field's text");
            ui.shortcut("Primary+A");
            edit(cutItem);
            check(clipboard() == "Hi Ada" && field.text().empty(), "Edit > Cut did not cut the name field's text");
            ui.rightClick(field);
            check(fieldMenu.isOpen(), "the name field's context menu did not open again");
            ui.click(fieldPasteItem);
            check(field.text() == "Hi Ada", "Paste in the name field's context menu did not paste");
            // So does the toolbar, where Undo and Redo are in the overflow menu: neither its button nor
            // the menu takes the text away from them.
            auto overflowed = [&](const char* name) {
                ui.click(*toolbar.overflowButton());
                ui.click(ui.find(name, wb::AccessRole::MenuItem));
            };
            overflowed("Undo");
            check(field.text().empty() && field.hasFocus() && history.index() == atStart + 1,
                  "Undo in the toolbar's overflow menu did not undo in the name field alone");
            overflowed("Redo");
            check(field.text() == "Hi Ada" && history.index() == atStart + 1,
                  "Redo in the toolbar's overflow menu did not redo in the name field alone");
            // The Hierarchy has no text: Undo is the scene's.
            tree.focus();
            ui.click(ui.find("Edit"));
            check(!cutItem.enabled() && !copyItem.enabled() && !pasteItem.enabled() && undoItem.enabled() &&
                      undoItem.text().starts_with("Undo New"),
                  "Edit does not offer the scene's Undo alone with the Hierarchy focused");
            ui.click(undoItem);
            check(history.index() == atStart && objects.size() == objectsBefore && field.text() == "Hi Ada",
                  "Edit > Undo with the Hierarchy focused did not undo in the scene");
            // A field that can't redo leaves it to the scene.
            field.focus();
            edit(redoItem);
            check(history.index() == atStart + 1 && field.text() == "Hi Ada",
                  "Edit > Redo with nothing to redo in the name field did not redo in the scene");
            field.setText("");
            tree.focus();
            undoCmd.trigger();
            history.clear();
        }

        // Dragging the dock splitter handle right of the Hierarchy 40 to the right widens it,
        // and the layout's weights follow.
        if (wb::DockStack* hs = stackOf(hierarchy);
            hs && dynamic_cast<wb::Splitter*>(hs->parent())) {
            auto& split = static_cast<wb::Splitter&>(*hs->parent());
            const std::string weightsBefore = space.saveLayout();
            const wb::Rect hb = hs->bounds();
            const float before = hb.w;
            const wb::Vec2 handle{hb.x + hb.w + split.handleThickness() / 2, hb.y + hb.h / 2};
            ui.drag(handle, wb::Vec2{handle.x + 40, handle.y});
            ui.wait(0);
            check(hs->bounds().w > before + 30,
                  "dragging the dock splitter handle did not resize the panes");
            check(space.saveLayout() != weightsBefore,
                  "dragging the dock splitter handle did not change the weights");
        } else {
            check(false, "the Hierarchy is not in a dock splitter");
        }

        // Commands: New twice, Undo, Redo.
        newCmd.trigger();
        newCmd.trigger();
        undoCmd.trigger();
        check(objects.size() == 1 && store->childCount(sceneRoot) == 4,
              "Undo did not remove the second object");
        redoCmd.trigger();
        check(objects.size() == 2 && undoCmd.enabled() && !redoCmd.enabled(),
              "Redo did not restore the object");

        // A click on the Save tool button saves (a toast) and marks the history clean.
        ui.wait(0);
        check(!saveButton.visibleBounds().empty(),
              "the Save tool button does not fit its narrow panel");
        ui.click(saveButton);
        check(history.isClean(), "clicking the Save tool button did not save");

        toolbarCmd.trigger();
        check(!toolHost.visible(), "Show Toolbar did not hide the toolbar");
        toolbarCmd.trigger();
        wb::Command* light = reg.find("view.theme.light");
        wb::Command* editorDark = reg.find("view.theme.editor-dark");
        check(light && editorDark, "the theme commands are missing");
        if (light && editorDark) {
            light->trigger();
            check(&ctx.theme() == lightTheme.get(), "the Light theme was not applied");
            editorDark->trigger();
            check(!light->checked() && &ctx.theme() == editorDarkTheme.get(),
                  "the theme radio group did not switch back to Editor Dark");
        }
        ui.wait(0);

        // Console's tab onto the Scene stack's centre (off its markers): tabbed there.
        ui.press(ui.find("Console"));
        const wb::Rect sceneArea = scene.bounds();
        ui.moveTo(wb::Vec2{sceneArea.x + sceneArea.w / 2 + 30, sceneArea.y + sceneArea.h / 2 + 30});
        check(ctx.dragActive(), "dragging Console's tab did not start a dock drag");
        ui.release();
        check(stackOf(console) && stackOf(console) == stackOf(scene) && stackOf(scene)->currentPanel() == &console,
              "dropping Console on the Scene stack's centre did not tab it there");

        // Inspector onto the Project stack's left zone: split beside it.
        ui.press(ui.find("Inspector"));
        const wb::Rect projectArea = project.bounds();
        ui.moveTo(wb::Vec2{projectArea.x + projectArea.w * 0.1f, projectArea.y + projectArea.h * 0.6f});
        check(ctx.dragActive(), "dragging Inspector's tab did not start a dock drag");
        ui.release();
        ui.wait(0);
        {
            const wb::DockStack* is = stackOf(inspector);
            const wb::DockStack* ps = stackOf(project);
            check(is && ps && is != ps && is->parent() == ps->parent() &&
                      is->bounds().x + is->bounds().w <= ps->bounds().x + 1,
                  "dropping Inspector on the Project stack's left zone did not split it there");
        }

        // Game out over the menu bar: no target there, so it floats in a frame.
        ui.press(ui.find("Game"));
        ui.moveTo(bar);
        check(ctx.dragActive(), "dragging Game's tab did not start a dock drag");
        ui.release();
        ui.wait(0);
        check(game.isFloating() && space.frames().size() == 1,
              "dropping Game over the menu bar did not float it");

        // The frame's empty tab strip moves it.
        if (space.frames().size() == 1 && stackOf(game)) {
            wb::DockFrame& frame = *space.frames().front();
            const wb::Rect before = frame.frameRect();
            const wb::Vec2 grab = stripSpot(*stackOf(game));
            ui.drag(grab, wb::Vec2{grab.x + 80, grab.y + 200});
            ui.wait(0);
            const wb::Rect after = frame.frameRect();
            check(space.frames().size() == 1 && after.x == before.x + 80 &&
                      after.y == before.y + 200,
                  "dragging the frame's strip did not move it");
        }
        ui.wait(0);

        // Game's tab back onto the Scene stack's bar: docked there, the frame gone.
        if (const wb::DockStack* ss = stackOf(scene)) {
            const wb::Vec2 target = stripSpot(*ss);
            ui.press(ui.find("Game"));
            ui.moveTo(target);
            check(game.isFloating() && ctx.dragActive(),
                  "dragging Game's tab out of its frame did not start a dock drag");
            const wb::Rect fr =
                space.frames().empty() ? wb::Rect{} : space.frames().front()->frameRect();
            check(!fr.contains(target), "the frame covers the Scene stack's tab bar");
            ui.release();
            ui.wait(0);
            check(stackOf(game) == stackOf(scene) && !game.isFloating() && space.frames().empty(),
                  "dropping Game on the Scene stack's bar did not dock it back");
        } else {
            check(false, "Scene is in no dock stack");
        }

        // A double click on a tab maximises its panel; another restores the layout.
        ui.doubleClick(ui.find("Scene"));
        ui.wait(0);
        check(space.maximized() == &scene && !stackOf(hierarchy),
              "a double click on the Scene tab did not maximise it");
        ui.doubleClick(ui.find("Scene"));
        ui.wait(0);
        check(space.maximized() == nullptr && stackOf(hierarchy) != nullptr,
              "a second double click on the Scene tab did not restore the layout");

        // Escape in the middle of a drag of the current Scene tab (a press on another tab would
        // select it) cancels it: the layout stays as it was.
        {
            const std::string before = space.saveLayout();
            ui.press(ui.find("Scene"));
            ui.moveTo(hierarchy);
            check(ctx.dragActive(), "dragging Scene's tab did not start a dock drag");
            ui.key(wb::Key::Escape);
            check(!ctx.dragActive(), "Escape did not end the dock drag");
            ui.release();
            ui.wait(0);
            check(space.saveLayout() == before && !scene.isFloating(),
                  "Escape in the middle of a dock drag changed the layout");
        }

        // The Window menu: unchecking Hierarchy closes it, checking it shows it again; Scene
        // cannot be closed.
        if (wb::Command* hc = reg.find("window.hierarchy"); hc && reg.find("window.scene")) {
            hc->trigger();
            ui.wait(0);
            check(!hierarchy.isOpen() && !hc->checked(), "Window > Hierarchy did not close it");
            hc->trigger();
            ui.wait(0);
            check(hierarchy.isOpen() && hc->checked(), "Window > Hierarchy did not show it again");
            check(!reg.find("window.scene")->enabled(),
                  "Window > Scene is enabled although Scene cannot close");
        } else {
            check(false, "the Window menu's commands are missing");
        }

        // Save Layout, Reset Layout, Load Layout: the loaded layout is the saved one.
        saveLayoutCmd.trigger();
        const std::string saved = savedLayout;
        resetLayoutCmd.trigger();
        ui.wait(0);
        check(space.saveLayout() == defaultLayout && space.saveLayout() != saved,
              "Reset Layout did not restore the starting layout");
        loadLayoutCmd.trigger();
        ui.wait(0);
        check(!saved.empty() && space.saveLayout() == saved,
              "Load Layout did not restore the saved layout");

        // OS windows (offscreen knows window positions; a window shows after its first frame,
        // and offscreen re-centres a window when it shows, so positions are read back with
        // windowOrigin rather than assumed). Inspector is torn off into an OS window by a drag
        // out of the main window, dragged back onto the Scene stack from that window, torn off
        // again, the layout saved, the window closed (its panel closes), the layout loaded (the
        // window is back), Dock To... clicked onto the Project stack, and Escape pressed in the
        // middle of a tear-off drag.
        {
            wb::PlatformBackend* plat = ctx.platform();
            // Frames until every window shows (at most a few).
            auto showWindows = [&] {
                for (int i = 0; i < 4; ++i) app.iterate(false);
                ui.wait(0);
            };
            // How many windows other than the main one are open (preview windows included).
            auto otherWindows = [&] {
                std::size_t n = 0;
                for (wb::Window* w : ctx.windows())
                    if (w != &win) ++n;
                return n;
            };
            auto previewShown = [&] {
                for (wb::Window* w : ctx.windows())
                    if (w->kind() == wb::WindowKind::Preview) return true;
                return false;
            };
            // Window w's layout point p in the desktop space, and back.
            auto toDesktop = [&](const wb::Window& w, wb::Vec2 p) -> std::optional<wb::Vec2> {
                const std::optional<wb::Vec2> o = plat->windowOrigin(w.id());
                if (!o) return std::nullopt;
                const float k = ctx.userScale() * plat->windowScale(w.id());
                return wb::Vec2{o->x + p.x * k, o->y + p.y * k};
            };
            auto fromDesktop = [&](const wb::Window& w, wb::Vec2 d) {
                const wb::Vec2 o = plat->windowOrigin(w.id()).value_or(wb::Vec2{});
                const float k = ctx.userScale() * plat->windowScale(w.id());
                return wb::Vec2{(d.x - o.x) / k, (d.y - o.y) / k};
            };
            auto overlayHas = [](wb::Window& w, std::string_view type) {
                for (const auto& c : w.overlay().children())
                    if (c->typeName() == type) return true;
                return false;
            };
            // A point right of the main window, outside every window.
            const wb::Vec2 outside{win.size().w / ctx.userScale() + 300, 200};
            // Inspector's tab dragged out of the main window: an OS window takes it. False when no
            // dock drag starts.
            auto tearOff = [&] {
                ui.press(ui.find("Inspector"));
                ui.moveTo(outside);
                const bool started = ctx.dragActive();
                check(previewShown(),
                      "a tear-off drag outside the window showed no preview window");
                ui.release();
                ui.wait(0);
                return started;
            };
            showWindows();
            check(plat->windowOrigin(win.id()).has_value(),
                  "the main window reports no position under offscreen");

            check(tearOff(), "dragging Inspector's tab did not start a dock drag");
            check(space.floatWindows().size() == 1 && otherWindows() == 1 &&
                      inspector.window() == space.floatWindows().front() &&
                      inspector.window() != &win,
                  "dragging Inspector out of the main window did not tear it off");
            showWindows();

            // Its tab, from its window, onto the Scene stack: re-docked, the window gone.
            wb::Window* fw = space.floatWindows().empty() ? nullptr : space.floatWindows().front();
            const std::optional<wb::Vec2> fo = fw ? plat->windowOrigin(fw->id()) : std::nullopt;
            check(fo.has_value(), "the torn-off window reports no position once shown");
            // The Edit commands are for the window they are used in: in Inspector's, where no text has the
            // focus, Undo is the scene's, though Notes in the main window still has its text and its focus.
            if (fw) {
                wb::TestDriver torn(*fw);
                const std::size_t entries = history.index();
                newCmd.trigger();
                notes.activate();
                ui.wait(0);
                notesEdit.focus();
                ui.type("Ada");
                if (ctx.platform()) ctx.platform()->setClipboardText("Eve");
                torn.click(torn.find("Inspector"));
                torn.shortcut("Primary+V");
                check(notesEdit.text() == "Ada", "Primary+V in Inspector's window pasted into Notes");
                torn.shortcut("Primary+Z");
                check(notesEdit.text() == "Ada", "Primary+Z in Inspector's window changed the text in Notes");
                check(history.index() == entries, "Primary+Z in Inspector's window did not undo in the scene");
                ui.shortcut("Primary+Z");
                check(notesEdit.text().empty() && history.index() == entries,
                      "Primary+Z in the main window did not undo in Notes");
                notesEdit.setText("");
                scene.activate();
                tree.focus();
                ui.wait(0);
            }
            if (fw && fo && stackOf(inspector) && stackOf(scene)) {
                // A point of the Scene stack's content that the float window does not cover.
                const float fs = plat->windowScale(fw->id());
                const wb::Rect fr{fo->x, fo->y, fw->size().w * fs, fw->size().h * fs};
                const wb::Rect sc = scene.bounds();
                std::optional<wb::Vec2> target;
                for (float fy : {0.5f, 0.2f, 0.8f})
                    for (float fx : {0.5f, 0.2f, 0.8f}) {
                        const auto d = toDesktop(win, {sc.x + sc.w * fx, sc.y + sc.h * fy});
                        if (!target && d && !fr.contains(*d)) target = d;
                    }
                check(target.has_value(), "the torn-off window covers the whole Scene stack");
                if (target) {
                    wb::TestDriver torn(*fw);  // the drag's events go to the window it started in
                    torn.press(torn.find("Inspector"));
                    torn.moveTo(fromDesktop(*fw, *target));
                    check(ctx.dragActive(),
                          "dragging Inspector's tab in its window started no drag");
                    check(overlayHas(win, "DockDropOverlay"),
                          "dragging Inspector over the Scene stack showed no drop preview there");
                    torn.release();
                    ui.wait(0);
                    ui.wait(0);
                    check(inspector.window() == &win && space.floatWindows().empty() &&
                              otherWindows() == 0,
                          "dropping Inspector on the Scene stack from its window did not dock it");
                }
            }
            ui.wait(0);

            // Torn off again; Save Layout; closing its window closes Inspector (ClosePanels);
            // Load Layout brings the window back with Inspector.
            if (tearOff()) {
                showWindows();
                saveLayoutCmd.trigger();
                check(savedLayout.find(" os") != std::string::npos,
                      "Save Layout did not write the OS window");
                wb::Window* w =
                    space.floatWindows().empty() ? nullptr : space.floatWindows().front();
                check(w && w->requestClose(), "the torn-off window has no close handler");
                ui.wait(0);
                ui.wait(0);
                check(!inspector.isOpen() && space.floatWindows().empty() && otherWindows() == 0,
                      "closing the torn-off window did not close Inspector");
                loadLayoutCmd.trigger();
                ui.wait(0);
                check(inspector.isOpen() && space.floatWindows().size() == 1 &&
                          inspector.window() == space.floatWindows().front(),
                      "Load Layout did not bring back Inspector's OS window");
            } else {
                check(false, "dragging Inspector's tab did not start a second tear-off");
            }
            ui.wait(0);

            // Window > Dock To... for the active panel, then a click on the Project stack.
            inspector.activate();
            ui.wait(0);
            wb::Command* dockTo = reg.find("window.dock-to");
            check(dockTo != nullptr, "the Window menu has no Dock To...");
            if (dockTo && stackOf(project)) {
                dockTo->trigger();
                check(ctx.dragSticky(), "Dock To... did not start the pick mode");
                ui.click(project);
                ui.wait(0);
                ui.wait(0);
                check(!ctx.dragActive() && inspector.window() == &win &&
                          stackOf(inspector) == stackOf(project) && space.floatWindows().empty() &&
                          otherWindows() == 0,
                      "Dock To... and a click on the Project stack did not dock Inspector there");
            }
            ui.wait(0);

            // Escape in the middle of a tear-off drag: no window is left but the main one.
            {
                const std::string before = space.saveLayout();
                ui.press(ui.find("Inspector"));
                ui.moveTo(outside);
                check(ctx.dragActive(), "dragging Inspector's tab did not start a third dock drag");
                ui.key(wb::Key::Escape);
                ui.release();
                ui.wait(0);
                ui.wait(0);
                check(!ctx.dragActive() && otherWindows() == 0 && space.saveLayout() == before,
                      "Escape in the middle of a tear-off drag left a window or changed the "
                      "layout");
            }
        }

        // The toolbar's overflow menu from the keyboard: focus its button, Enter opens the
        // menu on its first item (Undo), Enter triggers it.
        ui.wait(0);
        wb::ToolbarOverflow* more = toolbar.overflowButton();
        check(more && more->visible() && !toolbar.overflowItems().empty(),
              "the toolbar in its narrow panel shows no overflow button");
        if (more && more->visible()) {
            int undone = 0;
            wb::ScopedConnection watch = undoCmd.triggered.connect([&undone] { ++undone; });
            more->focus();
            ui.key(wb::Key::Enter);
            wb::Menu* menu = toolbar.overflowMenu();
            check(menu && menu->isOpen(), "Enter on the overflow button did not open its menu");
            ui.key(wb::Key::Enter);
            check(undone == 1 && !(menu && menu->isOpen()),
                  "Enter in the overflow menu did not trigger Undo");
        }

        // The inspector and the file dialogs, with the Inspector back on the right.
        resetLayoutCmd.trigger();
        inspector.activate();
        ui.wait(0);
        ui.wait(0);
        // The file dialog that is open (null when none).
        auto openDialog = [&]() -> wb::FileDialog* {
            for (const auto& c : win.overlay().children())
                if (auto* d = dynamic_cast<wb::FileDialog*>(c.get()); d && d->isOpen()) return d;
            return nullptr;
        };
        using Path = std::vector<std::string>;
        // The text field of a "string" row.
        auto textOf = [](const wb::PropertyRow* r) -> std::string {
            const auto* tf = r ? dynamic_cast<const wb::TextField*>(r->editor()) : nullptr;
            return tf ? tf->text() : std::string("<no text field>");
        };
        check(!grid.visibleBounds().empty() && grid.properties().objects == 0,
              "the inspector is not shown empty after Reset Layout");

        // A click on Player in the Hierarchy inspects it.
        ui.click(ui.find("Player"));
        check(grid.properties().objects == 1 &&
                  textOf(grid.rowFor(Path{"name"})) == "Player",
              "a click on Player did not show it in the inspector");

        // Dragging the Rotation label 40 to the right raises the rotation as one undo entry,
        // "Edit Rotation"; Primary+Z restores the object and the field.
        {
            wb::PropertyRow* r = grid.rowFor(Path{"rotation"});
            wb::Label* label = r ? r->nameLabel() : nullptr;
            auto* editor = r ? dynamic_cast<wb::NumberField*>(r->editor()) : nullptr;
            const float before = playerObject.rotation;
            const std::size_t entries = history.index();
            if (label && editor) {
                ui.press(*label);  // scrolled into view, so its place is read after it
                const wb::Rect at = label->bounds();
                ui.moveTo(wb::Vec2{at.x + at.w / 2 + 40, at.y + at.h / 2});
                ui.release();
            }
            check(label && editor && dynamic_cast<wb::DragLabel*>(label) &&
                      playerObject.rotation > before && history.index() == entries + 1 &&
                      history.undoLabel() == "Edit Rotation",
                  "dragging the Rotation label did not raise the rotation as one undo entry");
            ui.shortcut("Primary+Z");
            check(editor && playerObject.rotation == before && editor->value() == before &&
                      history.index() == entries,
                  "Primary+Z did not restore the rotation in the object and its field");
        }

        // A typed name and Enter rename Player, and its Hierarchy item.
        {
            wb::PropertyRow* r = grid.rowFor(Path{"name"});
            auto* editor = r ? dynamic_cast<wb::TextField*>(r->editor()) : nullptr;
            if (editor) {
                ui.click(*editor);
                ui.shortcut("Primary+A");
                ui.type("Hero");
                ui.key(wb::Key::Enter);
            }
            check(editor && playerObject.name == "Hero" && store->text(player, 0) == "Hero" &&
                      history.undoLabel() == "Edit Name",
                  "typing Hero and Enter into Name did not rename Player");
        }

        // The naming rule in the Name field: another object's name is refused (nothing is set,
        // the field says why); Escape ends the refused edit and the field shows Hero again.
        {
            wb::PropertyRow* r = grid.rowFor(Path{"name"});
            auto* editor = r ? dynamic_cast<wb::TextField*>(r->editor()) : nullptr;
            if (editor) {
                ui.click(*editor);
                ui.shortcut("Primary+A");
                ui.type("Main Camera");
                ui.key(wb::Key::Enter);
            }
            check(editor && playerObject.name == "Hero" &&
                      editor->invalidReason() == "Another object is named Main Camera",
                  "Main Camera typed into Hero's Name was not refused with its reason");
            ui.key(wb::Key::Escape);
            check(editor && editor->invalidReason().empty() && editor->text() == "Hero" && playerObject.name == "Hero",
                  "Escape did not end the refused Name edit");
        }

        // Active is a Switch (the "switch" editor): a press turns Player off as one undo entry,
        // "Edit Active"; Undo turns it on again, in the object and the Switch.
        {
            wb::PropertyRow* r = grid.rowFor(Path{"active"});
            auto* sw = r ? dynamic_cast<wb::Switch*>(r->editor()) : nullptr;
            check(sw && sw->checked(), "Active does not show a Switch that is on");
            if (sw) ui.click(*sw);
            check(sw && !playerObject.active && !sw->checked() && history.undoLabel() == "Edit Active",
                  "a press on the Active Switch did not turn Player off as one undo entry");
            undoCmd.trigger();
            check(sw && playerObject.active && sw->checked(),
                  "Undo did not turn Active back on in the object and its Switch");
        }

        // Shown from is a DateField (the "date" editor): empty ("Always"), then a typed date and
        // Enter set it as one undo entry; Undo from the Hierarchy empties it again.
        {
            wb::PropertyRow* r = grid.rowFor(Path{"showFrom"});
            auto* dateField = r ? dynamic_cast<wb::DateField*>(r->editor()) : nullptr;
            check(dateField && !dateField->date() && dateField->textField().placeholder() == "Always",
                  "Shown from does not show an empty DateField");
            if (dateField) {
                ui.click(dateField->textField());
                ui.type("2027-12-01");
                ui.key(wb::Key::Enter);
            }
            check(dateField && playerObject.showFrom == wb::Date{2027, 12, 1} &&
                      dateField->date() == playerObject.showFrom && history.undoLabel() == "Edit Shown from",
                  "a date typed into Shown from and Enter did not set it as one undo entry");
            tree.focus();  // in the field, Undo would be for its typed text
            undoCmd.trigger();
            check(dateField && !playerObject.showFrom && !dateField->date(), "Undo did not empty Shown from");
        }

        // Rename (F2) edits Hero's name over its Hierarchy row, selected whole. Main Camera's name
        // and an empty one are refused: the editor stays open and says why. "Hero 2" and Enter
        // rename the object, its item and its Name field as one undo entry; Undo brings Hero back.
        {
            wb::TextField* editor = nullptr;  // the open edit's field, null without one
            wb::ScopedConnection started = tree.editStarted.connect(
                [&](wb::ItemKey item, std::size_t, wb::TextField& f) { editor = item == player ? &f : nullptr; });
            wb::ScopedConnection ended =
                tree.editEnded.connect([&](wb::ItemKey, std::size_t, bool) { editor = nullptr; });
            const std::size_t entries = history.index();
            auto named = [&](const std::string& name) {
                return playerObject.name == name && store->text(player, 0) == name &&
                       textOf(grid.rowFor(Path{"name"})) == name;
            };
            auto refused = [&](std::string_view reason) {
                return editor && editor->hasFocus() && editor->invalidReason() == reason && named("Hero") &&
                       history.index() == entries;
            };
            ui.key(wb::Key::F2);
            check(editor && editor->hasFocus() && editor->text() == "Hero" && editor->selectedText() == "Hero",
                  "F2 did not open an editor over Hero's row with the name selected");
            ui.type("Main Camera");
            ui.key(wb::Key::Enter);
            check(refused("Another object is named Main Camera"),
                  "Rename did not refuse another object's name with its reason");
            ui.shortcut("Primary+A");
            ui.key(wb::Key::Backspace);
            ui.key(wb::Key::Enter);
            check(refused("A name cannot be empty"), "Rename did not refuse an empty name with its reason");
            ui.type("Hero 2");
            ui.key(wb::Key::Enter);
            check(!tree.editing() && tree.hasFocus() && named("Hero 2") && history.index() == entries + 1 &&
                      history.undoLabel() == "Rename Hero",
                  "Rename did not rename Hero as one undo entry");
            ui.shortcut("Primary+Z");
            check(named("Hero") && history.index() == entries, "Undo did not bring the name Hero back");
            // A screen reader's SetText may give the name it already has: no undo entry.
            const std::size_t recorded = history.count();
            check(!store->commitEdit(player, 0, "Hero") && named("Hero") && history.count() == recorded &&
                      history.index() == entries,
                  "giving Hero the name it has made an undo entry");

            // Edit > Rename with the Hierarchy closed shows it and starts the edit; Escape ends it.
            space.closePanel(hierarchy);
            ui.wait(0);
            ui.click(ui.find("Edit"));
            check(!hierarchy.isOpen() && editMenu.isOpen() && renameItem.enabled(),
                  "Edit does not offer Rename with the Hierarchy closed");
            ui.click(renameItem);
            ui.wait(0);
            check(hierarchy.isOpen() && editor && editor->hasFocus() && editor->text() == "Hero",
                  "Edit > Rename did not show the Hierarchy and edit Hero's name");
            ui.key(wb::Key::Escape);
            check(!tree.editing() && tree.hasFocus() && named("Hero") && history.index() == entries,
                  "Escape did not end the rename and keep the name");
        }

        // Primary+click on Main Camera inspects both; Position X differs (the dash), Z agrees.
        {
            ui.click(ui.find("Main Camera"), {.mods = {.primary = true}});
            check(grid.properties().objects == 2,
                  "Primary+click on Main Camera did not add it to the inspected objects");
            wb::PropertyRow* r = grid.rowFor(Path{"position"});
            const std::vector<wb::NumberField*> xyz =
                r && r->editor() ? r->editor()->findChildren<wb::NumberField>() : std::vector<wb::NumberField*>{};
            check(xyz.size() == 3 && xyz[0]->mixed() && !xyz[2]->mixed(),
                  "Position X of Main Camera and Player does not show the mixed dash");
            // 5 typed into X and Enter: both X are 5, each Y stays its own.
            if (xyz.size() == 3) {
                ui.click(*xyz[0]);
                ui.type("5");
                ui.key(wb::Key::Enter);
            }
            check(mainCamera.position.x == 5 && playerObject.position.x == 5 &&
                      mainCamera.position.y == 1 && playerObject.position.y == 0.5f &&
                      xyz.size() == 3 && !xyz[0]->mixed() && xyz[1]->mixed(),
                  "5 typed into the mixed Position X did not set X alone on both objects");
        }

        // Tags' "+" appends an element to both objects' tags.
        {
            wb::PropertyRow* r = grid.rowFor(Path{"tags"});
            wb::Button* plus = r ? buttonIn(*r, "+") : nullptr;
            if (plus) ui.click(*plus);
            check(plus && mainCamera.tags.size() == 3 && playerObject.tags.size() == 3 &&
                      history.undoLabel() == "Add Tags Element",
                  "a click on Tags' + did not add a third element to both objects");
            // Expanded by Right on the focused row, element 2's grip dragged above element 0
            // moves it first.
            if (r) {
                r->focus();
                ui.key(wb::Key::Right);
            }
            check(r && r->expanded() && grid.rowFor(Path{"tags", "2"}),
                  "Right on the focused Tags row did not expand its elements");
            wb::PropertyRow* last = grid.rowFor(Path{"tags", "2"});
            wb::PropertyRow* first = grid.rowFor(Path{"tags", "0"});
            if (last) ui.hover(*last);  // scrolls it into view
            const std::optional<wb::Rect> grip = last ? last->grip() : std::nullopt;
            if (grip && first) {
                const wb::Rect to = first->bounds();
                ui.drag(*grip, wb::Vec2{grip->x + grip->w / 2, to.y + to.h * 0.25f});
                ui.wait(0);
            }
            check(grip && first &&
                      mainCamera.tags == std::vector<std::string>{"", "camera", "main"} &&
                      playerObject.tags == std::vector<std::string>{"", "player", "hero"} &&
                      history.undoLabel() == "Move Tags Element",
                  "dragging element 2's grip above element 0 did not move it first");
        }

        // Tint's popup: a press in the colour area's top-right corner gives every object full
        // saturation and value; Escape closes it and restores each object's tint.
        {
            wb::PropertyRow* r = grid.rowFor(Path{"tint"});
            auto* tint = r ? dynamic_cast<wb::ColorButton*>(r->editor()) : nullptr;
            const wb::ColorF cameraBefore = mainCamera.tint, playerBefore = playerObject.tint;
            const std::size_t entries = history.index();
            if (tint) ui.click(*tint);
            ui.wait(0);
            wb::ColorPicker* picker = tint ? tint->picker() : nullptr;
            check(tint && tint->isOpen() && picker, "a click on Tint did not open its picker");
            if (tint && tint->isOpen() && picker) {
                const wb::Rect a = picker->areaRect();
                ui.click(wb::Vec2{a.x + a.w - 0.25f, a.y + 0.25f});
                const wb::Hsv cam = wb::toHsv(mainCamera.tint), pl = wb::toHsv(playerObject.tint);
                check(cam.s > 0.99f && cam.v > 0.99f && pl.s > 0.99f && pl.v > 0.99f,
                      "a press in the colour area's top-right did not give both tints s 1 and v 1");
                ui.key(wb::Key::Escape);
                check(!tint->isOpen() && mainCamera.tint == cameraBefore &&
                          playerObject.tint == playerBefore && history.index() == entries,
                      "Escape in the Tint popup did not restore each object's tint");
            }
        }
        ui.wait(0);

        // Mesh's "..." opens the file dialog (Meshes filter); a double click on a .mesh file
        // sets every object's mesh.
        {
            wb::PropertyRow* r = grid.rowFor(Path{"mesh"});
            wb::Button* browse = r ? buttonIn(*r, "…") : nullptr;
            if (browse) ui.click(*browse);
            ui.wait(0);
            if (wb::FileDialog* d = openDialog()) {
                if (d->directory() != "/project/meshes")
                    ui.doubleClick(ui.find("meshes"));
                check(d->directory() == "/project/meshes",
                      "Mesh's file dialog did not reach the meshes folder");
                ui.doubleClick(ui.find("rock.mesh"));
                ui.wait(0);
                check(!openDialog() && mainCamera.mesh == "/project/meshes/rock.mesh" &&
                          playerObject.mesh == "/project/meshes/rock.mesh",
                      "a double click on rock.mesh did not set both meshes");
            } else {
                check(false, "a click on Mesh's ... button showed no file dialog");
            }
        }
        ui.wait(0);

        // An asset dragged from the Project list onto Mesh sets its path ("Drop on Mesh").
        project.activate();
        ui.wait(0);
        ui.wait(0);
        {
            wb::PropertyRow* r = grid.rowFor(Path{"mesh"});
            if (r && r->nameLabel()) {
                ui.hover(*r->nameLabel());  // scrolls it into view: a move with the button down does not
                ui.press(ui.find("meshes/crate.mesh"));
                ui.moveTo(*r->nameLabel());
                check(ctx.dragActive(), "dragging an asset in the Project list started no drag");
                ui.release();
                ui.wait(0);
            }
            check(r && mainCamera.mesh == kAssets[0] && playerObject.mesh == kAssets[0] &&
                      history.undoLabel() == "Drop on Mesh",
                  "dropping the crate.mesh asset on Mesh did not set both meshes");
        }

        // "light" typed into the search field shows only the Light rows and their category;
        // clearing it brings every row back.
        {
            auto* search = grid.children().empty()
                               ? nullptr
                               : dynamic_cast<wb::TextField*>(grid.children().front().get());
            if (search) {
                ui.click(*search);
                ui.type("light");
            }
            ui.wait(0);
            std::vector<Path> shown;
            for (wb::PropertyRow* r : grid.findChildren<wb::PropertyRow>())
                if (grid.rowFor(r->path()) == r) shown.push_back(r->path());
            check(search && grid.filterText() == "light" &&
                      shown == std::vector<Path>{{"light"}, {"lights"}} && grid.category("Lighting") &&
                      !grid.category("Transform") && !grid.category("Rendering"),
                  "searching for light did not show only the Light rows and their category");
            if (search) {
                ui.shortcut("Primary+A");
                ui.key(wb::Key::Backspace);
            }
            ui.wait(0);
            check(grid.filterText().empty() && grid.rowFor(Path{"name"}) && grid.category("Transform"),
                  "clearing the search did not bring the rows back");
        }

        // A click on the Transform header collapses it; it stays collapsed for another object.
        {
            wb::PropertyCategory* transform = grid.category("Transform");
            if (transform) ui.click(*transform);
            check(transform && !transform->expanded() && !grid.rowFor(Path{"rotation"}),
                  "a click on the Transform header did not collapse it");
            ui.click(ui.find("Directional Light"));
            check(grid.properties().objects == 1 &&
                      textOf(grid.rowFor(Path{"name"})) == "Directional Light",
                  "a click on Directional Light did not inspect it alone");
            wb::PropertyCategory* again = grid.category("Transform");
            check(again && !again->expanded() && !grid.rowFor(Path{"rotation"}) &&
                      grid.rowFor(Path{"light"}),
                  "the Transform category did not stay collapsed for another object");
        }
        ui.wait(0);

        // File > Open...: a double click on a folder enters it, one on a file opens it.
        openCmd.trigger();
        ui.wait(0);
        if (wb::FileDialog* d = openDialog()) {
            ui.doubleClick(ui.find("scenes"));
            check(d->directory() == "/project/scenes",
                  "a double click on the scenes folder did not enter it");
            ui.doubleClick(ui.find("main.scene"));
            ui.wait(0);
            check(!openDialog() && lastFileResult && lastFileResult->accepted &&
                      lastToast.find("/project/scenes/main.scene") != std::string::npos,
                  "a double click on main.scene did not open it with a toast naming it");
        } else {
            check(false, "File > Open... showed no file dialog");
        }
        ui.wait(0);

        // Save As...: a typed name and Enter save it with the .scene extension.
        lastFileResult.reset();
        saveAsCmd.trigger();
        ui.wait(0);
        if (wb::FileDialog* d = openDialog()) {
            ui.click(d->nameField());
            ui.shortcut("Primary+A");
            ui.type("level3");
            ui.key(wb::Key::Enter);
            ui.wait(0);
            check(!openDialog() && lastFileResult && lastFileResult->accepted &&
                      lastFileResult->paths.size() == 1 &&
                      lastFileResult->paths.front().ends_with(".scene") &&
                      lastToast.find(lastFileResult->paths.front()) != std::string::npos,
                  "Save As with a typed name did not save a .scene path");
        } else {
            check(false, "File > Save As... showed no file dialog");
        }
        ui.wait(0);

        // Open... and Escape: cancelled.
        lastFileResult.reset();
        openCmd.trigger();
        ui.wait(0);
        check(openDialog() != nullptr, "File > Open... showed no file dialog a second time");
        ui.key(wb::Key::Escape);
        ui.wait(0);
        check(!openDialog() && lastFileResult && !lastFileResult->accepted,
              "Escape in the file dialog did not cancel it");
        ui.wait(0);

        // Open... again: dragging the card's bottom-right corner makes it larger.
        openCmd.trigger();
        ui.wait(0);
        if (wb::FileDialog* d = openDialog()) {
            const wb::Rect before = d->cardRect();
            const wb::Vec2 corner{before.x + before.w - 2, before.y + before.h - 2};
            ui.drag(corner, wb::Vec2{corner.x + 60, corner.y + 40});
            ui.wait(0);
            const wb::Rect after = d->cardRect();
            check(after.w > before.w + 30 && after.h > before.h + 20,
                  "dragging the file dialog's corner did not resize its card");
            ui.key(wb::Key::Escape);
            ui.wait(0);
            check(!openDialog(), "Escape did not close the resized file dialog");
        } else {
            check(false, "File > Open... showed no file dialog a third time");
        }
        ui.wait(0);

        // Notes by real input: its tab clicked, a click into it, "hello", Enter, "world" and
        // Primary+Z (the typing run after Enter is one undo step), "world" again, Alt+click past
        // the end of the first line (a second caret) and "!" (typed at both carets), then
        // Primary+F, "world" and Enter (the match is selected) and Escape (the bar closes, focus
        // stays in Notes).
        //
        // Whether a click on p's tab shows p, in the stack it was in.
        auto clickTab = [&](const wb::DockPanel& p) {
            const wb::DockStack* s = stackOf(p);
            ui.click(ui.find(p.title(), wb::AccessRole::Tab));
            ui.wait(0);
            return s && stackOf(p) == s && s->currentPanel() == &p;
        };
        auto primaryText = [](const wb::TextEdit& te) {
            return te.document().text(te.selections()[te.primary()].range());
        };
        check(clickTab(notes) && !notesEdit.visibleBounds().empty(),
              "a click on the Notes tab did not show Notes");
        ui.click(notesEdit);
        check(notesEdit.hasFocus(), "a click into Notes did not focus it");
        ui.type("hello\nworld");
        check(notesEdit.text() == "hello\nworld", "typing hello, Enter, world into Notes failed");
        const std::size_t shellUndoIndex = history.index();
        ui.shortcut("Primary+Z");
        check(notesEdit.text() == "hello\n",
              "Primary+Z in Notes did not undo the typing run after Enter alone");
        check(history.index() == shellUndoIndex,
              "Primary+Z in Notes also reached the shell's Undo command");
        ui.type("world");
        ui.wait(0);
        if (const std::optional<wb::Rect> end = notesEdit.rectAt({0, 5})) {
            ui.click(wb::Vec2{end->x + 40, end->y + end->h / 2}, {.mods = {.alt = true}});
        } else {
            check(false, "Notes rectAt({0, 5}) is not in view for the Alt+click");
        }
        check(notesEdit.selections().size() == 2,
              "Alt+click past the end of Notes' first line did not add a second caret");
        ui.type("!");
        check(notesEdit.text() == "hello!\nworld!", "typing ! at two carets did not type two");
        ui.shortcut("Primary+F");
        wb::TextFindBar* findBar = notesEdit.findBar();
        check(notesEdit.findOpen() && findBar && findBar->findField().hasFocus(),
              "Primary+F in Notes did not open its find bar with the find field focused");
        ui.type("world");
        ui.key(wb::Key::Enter);
        check(primaryText(notesEdit) == "world" &&
                  notesEdit.selections()[notesEdit.primary()].range().start ==
                      wb::TextPosition{1, 0},
              "Enter in the find field did not select the match world");
        ui.key(wb::Key::Escape);
        check(!notesEdit.findOpen() && notesEdit.hasFocus(),
              "Escape did not close the find bar back to Notes");
        ui.wait(0);

        // View > Language > Francais by the mouse, with Notes' find bar open: the bar changes where
        // it stands, the shell's own menu does not, and numbers get a decimal comma. Then English
        // again the same way.
        {
            auto chooseLanguage = [&](std::string_view name) {
                ui.click(ui.find("View", wb::AccessRole::MenuItem));
                ui.click(ui.find("Language", wb::AccessRole::MenuItem));
                ui.click(ui.find(name, wb::AccessRole::MenuItem));
                ui.wait(0);
            };
            // The sun's light has an intensity of 1.5.
            const auto intensity = [&] {
                const wb::PropertyRow* r = grid.rowFor(Path{"light", "intensity"});
                const auto* number = r ? dynamic_cast<const wb::NumberField*>(r->editor()) : nullptr;
                return number ? number->text() : std::string("<no number field>");
            };
            if (wb::PropertyRow* lightRow = grid.rowFor(Path{"light"})) lightRow->setExpanded(true);
            ui.wait(0);
            notesEdit.focus();
            ui.shortcut("Primary+F");
            check(ui.exists("Find", wb::AccessRole::Toolbar) && intensity() == "1.5",
                  "the find bar and Intensity are not in English at the start");
            chooseLanguage("Fran\u00e7ais");
            findBar = notesEdit.findBar();
            check(frenchCmd.checked() && ctx.strings().language() == "fr" && ctx.strings().missing().empty(),
                  "View > Language > Francais did not load every text of fr.strings");
            check(ui.exists("Rechercher", wb::AccessRole::Toolbar) && !ui.exists("Find", wb::AccessRole::Toolbar) &&
                      findBar && findBar->findField().placeholder() == "Rechercher",
                  "the open find bar did not change to French");
            check(intensity() == "1,5", "Intensity did not get a decimal comma");
            check(wb::Date{2026, 8, 4}.format("D MMMM YYYY") == "4 ao\u00fbt 2026", "the month names are not French");
            chooseLanguage("English");
            check(englishCmd.checked() && ui.exists("Find", wb::AccessRole::Toolbar) && intensity() == "1.5" &&
                      wb::Date{2026, 8, 4}.format("D MMMM YYYY") == "4 August 2026",
                  "View > Language > English did not bring English back");
            notesEdit.closeFind();
            notesEdit.focus();
            if (wb::PropertyRow* lightRow = grid.rowFor(Path{"light"})) lightRow->setExpanded(false);
            ui.wait(0);
        }

        // View > Right-to-left Layout by the mouse: every widget is on the other side of the window, as wide as
        // before, so nothing is cut off that was not; then the same entry, where it is now, brings the first
        // layout back.
        {
            auto turnLayout = [&] {
                ui.click(ui.find("View", wb::AccessRole::MenuItem));
                ui.click(ui.find("Right-to-left Layout", wb::AccessRole::MenuItem));
                ui.moveTo(wb::Vec2{550, 300});  // no tooltip
                ui.wait(0.5);
            };
            const auto places = [&] {
                std::vector<wb::Rect> out;
                const auto walk = [&](const auto& self, const wb::Widget& w) -> void {
                    if (!w.visible()) return;
                    out.push_back(w.bounds());
                    for (const auto& c : w.children()) self(self, *c);
                };
                walk(walk, win.root());
                return out;
            };
            const float width = win.root().bounds().w;
            const std::vector<wb::Rect> before = places();
            check(hierarchy.bounds().x < width / 4 && inspector.bounds().x > width / 2,
                  "Hierarchy and Inspector are not at the left and right at the start");
            turnLayout();
            check(ctx.layoutDirection() == wb::LayoutDirection::RightToLeft && hierarchy.bounds().x > width / 2 &&
                      inspector.bounds().x < width / 4,
                  "View > Right-to-left Layout did not bring Hierarchy to the right and Inspector to the left");
            const std::vector<wb::Rect> turned = places();
            bool reflected = turned.size() == before.size();
            for (std::size_t i = 0; reflected && i < before.size(); ++i) {
                const wb::Rect& a = before[i];
                const wb::Rect& b = turned[i];
                reflected = std::fabs(width - a.x - a.w - b.x) <= 0.5f && std::fabs(a.w - b.w) <= 0.5f &&
                            a.y == b.y && a.h == b.h;
            }
            check(reflected, "right to left a widget is not the reflection of where it was");
            ui.click(ui.find("Hero", wb::AccessRole::TreeItem));
            check(inspected.size() == 1 && inspected.front() == &playerObject,
                  "right to left a click on Hero in the Hierarchy did not select it");
            ui.click(ui.find("Directional Light"));
            notesEdit.focus();
            turnLayout();
            check(ctx.layoutDirection() == wb::LayoutDirection::LeftToRight && places() == before,
                  "View > Right-to-left Layout did not bring the first layout back");
        }

        // Notes' hooks by real input: Primary+A and an outline typed over the text (taller than
        // the panel, so its content height shows hidden lines), Primary+Home, then 0.35 s (the
        // fold regions and the TODO marks refresh 0.3 s after the last edit). A press on the
        // bookmarks gutter on line 2 (a marker), on line 3's fold arrow (its lines hidden: the
        // content is shorter), a click on line 3 and Primary+Shift+] (unfolded), the pointer
        // resting on line 2's TODO for 0.6 s (the tooltip "Task marker"), a right press there
        // (the menu has Copy) and Escape.
        ui.shortcut("Primary+A");
        std::string outline = "Notes\nTODO: tidy the scene\nTasks\n    light the level\n    place the player\nDone";
        for (int i = 1; i <= 60; ++i) outline += "\nLog entry " + std::to_string(i);
        ui.send(wb::TextInputEvent{outline});  // at once, as pasted: typed, each Enter would indent too
        ui.shortcut("Primary+Home");
        ui.wait(0.35);
        ui.wait(0);
        check(notesEdit.foldRegions().size() == 1 && notesEdit.foldRegions()[0].startLine == 2 &&
                  notesEdit.foldRegions()[0].endLine == 4,
              "Notes did not refresh its indentation folds 0.3 s after the edit");
        check(notesEdit.decorations(todoLayer).size() == 1 &&
                  notesEdit.lineSpans(todoSpans, 1).size() == 1,
              "Notes did not mark its TODO with a decoration and a span");
        // A line's row in Notes, and the x where the gutter's columns end (the text box's left).
        auto notesRow = [&](std::size_t line) {
            return notesEdit.rectAt({line, 0}).value_or(wb::Rect{});
        };
        {
            const wb::Rect row = notesRow(1);
            const float gutterLeft = row.x - notesEdit.gutterWidth();
            ui.click(wb::Vec2{gutterLeft + 6, row.y + row.h / 2});  // the bookmarks column, 12 wide
            const wb::GutterMarker* mark = notesEdit.gutterMarker("bookmarks", 1);
            check(!row.empty() && mark && mark->cls == "bookmark",
                  "a press on the bookmarks gutter of line 2 did not add a bookmark");
        }
        {
            const float before = notesEdit.contentSize().h;
            const wb::Rect row = notesRow(2);
            ui.click(wb::Vec2{row.x - notesEdit.lineHeight() / 2, row.y + row.h / 2});  // the folding column
            ui.wait(0);
            check(!row.empty() && notesEdit.isFolded(2) && notesEdit.isLineHidden(3) &&
                      notesEdit.contentSize().h < before,
                  "a press on line 3's fold arrow did not hide its lines");
            const wb::Rect shown = notesRow(2);
            ui.click(wb::Vec2{shown.x + 8, shown.y + shown.h / 2});
            ui.key(wb::Key::RightBracket, {.shift = true, .primary = true});
            ui.wait(0);
            check(!notesEdit.isFolded(2) && !notesEdit.isLineHidden(3) &&
                      std::abs(notesEdit.contentSize().h - before) < 0.5f,
                  "Primary+Shift+] on line 3 did not unfold it");
        }
        {
            const wb::Rect todo = notesEdit.rectAt({1, 1}).value_or(wb::Rect{});
            ui.hover(todo);
            ui.wait(0.6);
            check(!todo.empty() && ui.exists("Task marker", wb::AccessRole::Tooltip),
                  "resting on a TODO in Notes did not show the tooltip Task marker");
            ui.rightClick(todo);
            check(ui.exists("Copy", wb::AccessRole::MenuItem),
                  "a right press on Notes' text did not open its menu with Copy");
            ui.key(wb::Key::Escape);
            check(!ui.exists("Copy", wb::AccessRole::MenuItem), "Escape did not close Notes' context menu");
        }
        ui.wait(0);

#if WB_HAVE_CODE
        // Script by real input (Layer 2f-1), each character typed as its own event: its tab
        // clicked, a click past line 3's end, "Engine.sp" (the list shows spawn), Enter (the
        // snippet: its name argument selected), "hero" in quotes, Tab, 1, Tab, 2, Tab (the line
        // reads Engine.spawn("hero", 1, 2)), Enter and Engine.bogus() (the frames run until the
        // diagnostics gutter marks that line with a warning, at most 5 s of App time), Alt+Up (the
        // line moves up) and Primary+/ (it is commented out). Then F12 on Engine.find and the
        // pointer resting on Engine.spawn. With a language server (WB_SHELL_LSP) the run below
        // takes its place, since the server's own answers (priority 10) join EngineApiService's.
#if WB_SHELL_HAS_LSP
        const bool scriptHasLsp = scriptLsp != nullptr;
#else
        const bool scriptHasLsp = false;
#endif
        const char* lspWanted = SDL_getenv("WB_SHELL_LSP");
        check(!(lspWanted && *lspWanted) || scriptHasLsp,
              "WB_SHELL_LSP is set but the Script panel has no language server");
        if (!scriptHasLsp) {
            check(clickTab(script) && !scriptEdit.visibleBounds().empty(),
                  "a click on the Script tab did not show Script");
            if (const std::optional<wb::Rect> end = scriptEdit.rectAt({2, 0})) {
                ui.click(wb::Vec2{end->x + 40, end->y + end->h / 2});
            } else {
                check(false, "Script rectAt({2, 0}) is not in view");
            }
            check(scriptEdit.hasFocus() && scriptEdit.caret() == wb::TextPosition{2, 0},
                  "a click past line 3's end in Script did not put the caret there");
            ui.type("Engine.sp");
            const std::vector<std::string> labels = scriptCode.completionLabels();
            check(scriptCode.completionOpen() && labels == std::vector<std::string>{"spawn"},
                  "typing Engine.sp in Script did not show spawn in the completion list");
            ui.key(wb::Key::Enter);
            check(scriptEdit.document().lineText(2) == "Engine.spawn(name, x, y)" &&
                      primaryText(scriptEdit) == "name",
                  "Enter on spawn did not insert its snippet with the name argument selected");
            ui.type("\"hero\"");
            ui.key(wb::Key::Tab);
            ui.type("1");
            ui.key(wb::Key::Tab);
            ui.type("2");
            ui.key(wb::Key::Tab);
            check(scriptEdit.document().lineText(2) == "Engine.spawn(\"hero\", 1, 2)" &&
                      scriptEdit.caret() == wb::TextPosition{2, scriptEdit.document().lineLength(2)},
                  "the snippet's stops did not take \"hero\", 1 and 2 (Tab to each, then to its end)");
            ui.key(wb::Key::Enter);
            ui.type("Engine.bogus()");
            check(scriptEdit.document().lineText(3) == "Engine.bogus()",
                  "typing Engine.bogus() on a new line in Script failed");
            // The service publishes 0.3 s after the last edit: poll the frames, no fixed wait.
            ui.waitUntil([&] { return scriptEdit.gutterMarker("diagnostics", 3) != nullptr; }, 5,
                         "Script's gutter marker on Engine.bogus()");
            const wb::GutterMarker* warning = scriptEdit.gutterMarker("diagnostics", 3);
            check(warning && warning->cls == "warning" && warning->tooltip == "unknown Engine member",
                  "Script's gutter did not mark Engine.bogus() with an unknown-member warning");
            ui.key(wb::Key::Up, {.alt = true});
            check(scriptEdit.document().lineText(2) == "Engine.bogus()" &&
                      scriptEdit.document().lineText(3) == "Engine.spawn(\"hero\", 1, 2)",
                  "Alt+Up in Script did not move the line up");
            ui.shortcut("Primary+/");
            check(scriptEdit.document().lineText(2) == "-- Engine.bogus()",
                  "Primary+/ in Script did not comment the line out");
            // F12 on Engine.find (line 6) selects find in the Engine table's line; the pointer
            // resting on Engine.spawn (line 4) shows its signature in the hover card.
            const std::size_t findAt = scriptEdit.document().lineText(5).find("find");
            scriptEdit.setSelection({{5, findAt + 1}, {5, findAt + 1}});
            ui.key(wb::Key::F12);
            const std::string declared = scriptEdit.document().lineText(1);
            check(primaryText(scriptEdit) == "find" && scriptEdit.caret().line == 1 &&
                      scriptEdit.selections()[scriptEdit.primary()].range().start.column ==
                          declared.find("find ="),
                  "F12 on Engine.find did not select find in the Engine table's line");
            if (const std::optional<wb::Rect> spawnAt = scriptEdit.rectAt({3, 9})) {
                ui.hover(*spawnAt);
                ui.wait(0.6);
                ui.wait(0);
            }
            check(scriptCode.hoverOpen(), "resting on Engine.spawn in Script did not show its hover card");
            ui.hover(tree);
            ui.key(wb::Key::Escape);
        }
        ui.wait(0);
#endif

#if WB_SHELL_HAS_LSP
        // Script with its language server (Layer 2f-2; the fake server of the LSP smoke test):
        // the client reaches Running, "bad" typed at the end of the script (the server's warning
        // squiggle appears), Enter and "al", Primary+Space (the list shows the server's alpha),
        // Escape; then Restart Language Server: the old client leaves the CodeEditor and goes, the
        // new one reaches Running, and the CodeEditor holds exactly one LSP service (one "bad
        // word" warning). The server answers from its own process, so here a frame takes as long as
        // it says (setFrame) and each waitUntil gives the server that much real time, a generous
        // hang guard. At exit the client is shut down (after app.run(), below).
        if (scriptLsp) {
            using wb::code::LspState;
            ui.setFrame([&ctx](double seconds) {
                SDL_Delay(static_cast<Uint32>(std::ceil(seconds * 1000)));
                ctx.update(seconds);
            });
            auto running = [&] {
                ui.waitUntil([&] { return scriptLsp->state() != LspState::Starting; }, 60,
                             "the Script language server to start");
                return scriptLsp->state() == LspState::Running;
            };
            // The server's warnings on "bad" (one per occurrence and LSP service).
            auto badWords = [&] {
                std::size_t n = 0;
                for (const wb::code::Diagnostic& d : scriptCode.diagnostics())
                    if (d.message == "bad word" && d.severity == wb::code::Severity::Warning) ++n;
                return n;
            };
            const bool started = running();
            check(started, "the Script language server did not reach Running");
            if (!started) std::fprintf(stderr, "editor_shell smoke: %s\n", scriptLsp->failure().c_str());
            check(lspStatus->text() == "Language server: running",
                  "the status line does not show the Script language server running");
            check(clickTab(script) && !scriptEdit.visibleBounds().empty(),
                  "a click on the Script tab did not show Script");
            if (const std::optional<wb::Rect> line = scriptEdit.rectAt({2, 0})) {
                ui.click(wb::Vec2{line->x + 40, line->y + line->h / 2});
            } else {
                check(false, "Script rectAt({2, 0}) is not in view");
            }
            ui.shortcut("Primary+End");
            const std::size_t last = scriptEdit.document().lineCount() - 1;
            check(scriptEdit.hasFocus() && scriptEdit.caret() == wb::TextPosition{last, 0},
                  "Primary+End in Script did not put the caret at its end");
            ui.type("bad");
            ui.waitUntil([&] { return badWords() == 1; }, 30, "the language server's warning on bad typed in Script");
            const std::vector<wb::code::Diagnostic> at = scriptCode.diagnosticsAt({last, 1});
            check(at.size() == 1 && at[0].range == wb::TextRange{{last, 0}, {last, 3}},
                  "the language server's warning is not on the typed bad");
            ui.key(wb::Key::Enter);
            ui.type("al");
            check(scriptEdit.document().lineText(last + 1) == "al", "typing al on a new line in Script failed");
            ui.shortcut("Primary+Space");
            auto showsAlpha = [&] {
                const std::vector<std::string> labels = scriptCode.completionLabels();
                return std::find(labels.begin(), labels.end(), "alpha") != labels.end();
            };
            ui.waitUntil(showsAlpha, 30, "the language server's alpha in the list Primary+Space opens after al");
            ui.key(wb::Key::Escape);
            check(!scriptCode.completionOpen(), "Escape did not close Script's completion list");

            const std::weak_ptr<wb::code::LspClient> old = scriptLsp;
            restartLspCmd->trigger();
            ui.waitUntil([&] { return old.expired(); }, 10, "Restart Language Server to release the old client");
            check(scriptLsp && running(), "the restarted Script language server did not reach Running");
            ui.waitUntil([&] { return badWords() >= 1; }, 30, "the restarted language server's warning");
            ui.wait(0.2);  // a second LSP service would publish its own
            check(badWords() == 1,
                  "after Restart Language Server the CodeEditor does not hold exactly one LSP service");
            check(lspStatus->text() == "Language server: running",
                  "the status line does not show the restarted language server running");
            ui.setFrame({});
        }
        ui.wait(0);
#endif

        // The inspector's Description (a "text" editor) by real input: a click into it,
        // Primary+End, Enter and a second line, then Primary+Enter sets it as one undo entry
        // ("Edit Description"). A click on the Hierarchy moves focus out of the editor (its own
        // Primary+Z undoes inside its text, P15), then Primary+Z reaches the shell's undo stack
        // and restores the description.
        {
            wb::PropertyRow* r = grid.rowFor(Path{"description"});
            auto* editor = r ? dynamic_cast<wb::TextEdit*>(r->editor()) : nullptr;
            const std::string before = sun.description;
            const std::size_t entries = history.index();
            if (editor) {
                ui.click(*editor);
                ui.shortcut("Primary+End");
                ui.key(wb::Key::Enter);
                ui.type("Casts the shadows");
                ui.shortcut("Primary+Enter");
            }
            check(editor && sun.description == before + "\nCasts the shadows" &&
                      history.index() == entries + 1 && history.undoLabel() == "Edit Description",
                  "a second line and Primary+Enter in Description did not set it as one undo entry");
            ui.click(ui.find("Directional Light"));
            check(tree.hasFocus(),
                  "a click on the Hierarchy did not move focus out of the Description editor");
            ui.shortcut("Primary+Z");
            check(sun.description == before && history.index() == entries,
                  "Primary+Z after leaving Description did not restore it through the undo stack");
        }
        ui.wait(0);

        // The Console by real input: its tab clicked, a click into it, Primary+End and Primary+C
        // with an empty selection: the clipboard holds the newest message and its line break.
        check(clickTab(console) && !log.visibleBounds().empty(),
              "a click on the Console tab did not show the Console");
        ui.click(log);
        check(log.hasFocus(), "a click into the Console did not focus it");
        ui.shortcut("Primary+End");
        check(log.caret().line + 1 == log.document().lineCount() && log.selections().size() == 1 &&
                  log.selections().front().empty(),
              "Primary+End in the Console did not put the caret on its last line");
        const std::string newest = status.text();
        ui.shortcut("Primary+C");
        const std::string copied = ctx.platform() ? ctx.platform()->clipboardText() : std::string();
        check(!newest.empty() && copied == newest + "\n",
              "Primary+C in the Console did not copy its last line with its line break");
        ui.wait(0);

        quitCmd.trigger();
        if (!ok) return 1;
    }

    const int runResult = app.run();
#if WB_SHELL_HAS_LSP
    // Closing with the server running: it is asked to shut down (and runs the loop until it
    // exited, at most 10 s) before the App and its Context go.
    if (!stopScriptLsp(10) && smoke) {
        std::fprintf(stderr, "editor_shell smoke: the Script language server did not stop at exit: %s\n",
                     scriptLsp->failure().c_str());
        return 1;
    }
#endif
    return runResult;
} catch (const wb::TestDriverError& e) {
    std::fprintf(stderr, "editor_shell smoke: %s\n", e.what());
    return 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "editor_shell: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n",
                 e.what());
    return 1;
}
