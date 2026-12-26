#include <cmath>
#include <cstdio>
#include <format>
#include <string>
#include <string_view>

#include <widgetbox/property_grid.hpp>
#include <widgetbox/test_driver.hpp>
#include <widgetbox/text_edit.hpp>
#include <widgetbox/theme_file.hpp>
#include <widgetbox/tree_view.hpp>
#include <widgetbox/widgets.hpp>

#include "core/editor.hpp"
#include "core/format.hpp"
#include "core/scene_view.hpp"

namespace scene_editor {

namespace {

/// The tour's steps and checks, and the menu items it runs by their commands (a menu item and its
/// command share one path).
class Tour {
public:
    explicit Tour(Editor& editor) : e_(editor) {}

    int failures() const { return failures_; }

    void say(std::string_view step) {
        std::printf("scene-editor-tour %.*s\n", static_cast<int>(step.size()), step.data());
        std::fflush(stdout);
    }
    bool check(bool ok, std::string_view what) {
        if (!ok) {
            std::fprintf(stderr, "scene-editor-tour-check-failed: %.*s\n", static_cast<int>(what.size()), what.data());
            ++failures_;
        }
        return ok;
    }

    void trigger(std::string_view command) { check(e_.command(command).trigger(), std::format("{} ran", command)); }
    bool consoleHas(std::string_view text) const { return e_.consoleText().find(text) != std::string::npos; }

private:
    Editor& e_;
    int failures_ = 0;
};

}  // namespace

int runTour(Editor& e, std::string tmpDir) try {
    Tour t(e);
    wb::TestDriver ui(e.window());
    Document& doc = e.document();
    e.setPlay(false);
    e.setLook(Look::Plain);
    ui.wait(0);
    t.say("start");

    // A Button dragged from the Palette onto an empty part of the screen.
    const wb::Vec2 dropAt{1000, 300};
    if (!t.check(ui.exists("Button", wb::AccessRole::ListItem), "the Palette shows a Button row")) return 1;
    ui.drag(ui.find("Button", wb::AccessRole::ListItem), e.plainView().designToView(dropAt));
    Node* button = doc.selection().size() == 1 ? doc.scene().find(doc.selection().front()) : nullptr;
    if (!t.check(button && button->type == NodeType::Button, "the drop added a Button and selected it")) return 1;
    const NodeId id = button->id;
    const wb::Rect placed = nodeRect(*button);
    t.check(button->parent == &doc.scene().root(), "the Button went into the root");
    t.check(std::abs(placed.x + placed.w / 2 - dropAt.x) < 1 && std::abs(placed.y + placed.h / 2 - dropAt.y) < 1,
            "the Button is centred on the drop point");
    t.check(doc.undo().undoLabel() == "Add Button", "the drop is one undo entry");
    t.say(std::format("palette added '{}'", button->name));

    // Moved on the canvas by a drag (snapped to the grid).
    const wb::Rect from = e.plainView().designToView(placed);
    const wb::Vec2 by = wb::Vec2{60, 40} * e.plainView().viewScale();
    ui.drag(from, wb::Rect{from.x + by.x, from.y + by.y, from.w, from.h});
    const wb::Rect moved = nodeRect(*doc.scene().find(id));
    t.check(moved.x > placed.x + 40 && moved.y > placed.y + 24, "the drag moved the Button");
    t.check(std::fmod(moved.x, SceneView::kGrid) == 0, "the move snapped to the grid");
    t.say("canvas moved");

    t.trigger("edit.undo");
    t.check(nodeRect(*doc.scene().find(id)) == placed, "Undo put the Button back");
    t.trigger("edit.redo");
    t.check(nodeRect(*doc.scene().find(id)) == moved, "Redo moved it again");
    t.say("undo redo");

    // Renamed in its Hierarchy row: F2, an empty name refused, a new one, and one Undo.
    const std::string name = doc.scene().find(id)->name;
    const std::size_t entries = doc.undo().count();
    ui.key(wb::Key::F2);
    if (!t.check(e.hierarchy().editing(), "F2 edits the Button's name in the Hierarchy")) return 1;
    ui.key(wb::Key::Backspace);
    ui.key(wb::Key::Enter);
    t.check(e.hierarchy().editing() && doc.scene().find(id)->name == name, "an empty name is refused");
    ui.type("Start button");
    ui.key(wb::Key::Enter);
    t.check(!e.hierarchy().editing() && doc.scene().find(id)->name == "Start button", "Enter renamed the Button");
    t.check(doc.undo().count() == entries + 1, "the rename is one undo entry");
    t.trigger("edit.undo");
    t.check(doc.scene().find(id)->name == name, "Undo put the name back");
    t.say("renamed");

    // Its text set in the Inspector.
    wb::PropertyRow* text = e.inspector().rowFor({"text"});
    if (t.check(text != nullptr, "the Inspector shows the Button's text")) {
        text->context().apply(wb::PropertyValue(std::string("Start")));
        ui.wait(0);
        t.check(doc.scene().find(id)->text == "Start", "the Inspector set the text");
        auto* widget = dynamic_cast<wb::Button*>(e.plainView().widgetFor(id));
        t.check(widget && widget->text() == "Start", "the canvas shows the new text");
        t.check(doc.undo().undoLabel().find("Text") != std::string::npos, "the edit is an undo entry");
    }
    t.say("inspector text");

    // Both looks side by side, then back.
    t.trigger("look.both");
    ui.wait(0);
    t.check(!e.plainView().visibleBounds().empty() && !e.skinnedView().visibleBounds().empty(),
            "Both shows the two canvases");
    t.check(e.skinnedView().widgetFor(id) != nullptr, "the skinned canvas builds the Button too");
    t.trigger("look.plain");
    ui.wait(0);
    t.check(e.skinnedView().visibleBounds().empty(), "Plain hides the skinned canvas");
    t.say("looks");

    // Play mode: the Button reacts to a click and the Console says so.
    t.trigger("view.play");
    ui.wait(0);
    ui.click(ui.find(name));
    t.check(t.consoleHas(std::format("Button '{}' clicked", doc.scene().find(id)->name)), "the click reached the Console");
    t.trigger("view.play");
    t.check(!e.play(), "F5's command left Play mode");
    t.say("play click");

    // A skin broken and fixed: the canvas keeps the last good theme meanwhile.
    const std::string source = e.skinEditor().text();
    const auto good = e.skinTheme();
    t.check(!e.setSkinSource("Button {"), "a broken skin is refused");
    t.check(e.skinTheme() == good, "the canvas keeps the last good skin");
    t.check(t.consoleHas("Skin line 1"), "the Console names the broken line");
    t.check(e.setSkinSource(source), "the fixed skin parses");
    t.check(e.skinTheme() != good && e.skinTheme() != nullptr, "the fixed skin is applied");
    t.say("skin broken and fixed");

    // Saved, a new scene, and the file opened again.
    const std::string path = tmpDir + "/tour.wbscene";
    const std::string saved = writeScene(doc.scene());
    t.check(e.saveFile(path), "the scene saved");
    t.check(wb::readFileBytes(path) == saved, "the file holds the scene");
    t.check(e.title().find('*') == std::string::npos, "the title has no unsaved mark after saving");
    t.say("saved");
    t.trigger("file.new");
    ui.wait(0);
    t.check(doc.scene().root().children.empty() && e.path().empty(), "New gave an empty, untitled scene");
    t.say("new");
    t.check(e.openFile(path), "the file opened");
    ui.wait(0);
    t.check(writeScene(doc.scene()) == saved, "the opened scene is the saved one");
    t.say("opened");

    t.say(t.failures() == 0 ? "done" : std::format("failed checks={}", t.failures()));
    return t.failures() == 0 ? 0 : 1;
} catch (const wb::TestDriverError& error) {  // a step that a user could not do
    std::fprintf(stderr, "scene-editor-tour-check-failed: %s\n", error.what());
    return 1;
}

}  // namespace scene_editor
