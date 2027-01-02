#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "core/document.hpp"
#include "core/geometry.hpp"
#include "core/scene_view.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/test_driver.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

using namespace scene_editor;
using wb::Key;

namespace {

// The first node named `name` under `n`, depth first.
Node* named(Node& n, const std::string& name) {
    if (n.name == name) return &n;
    for (auto& c : n.children)
        if (Node* f = named(*c, name)) return f;
    return nullptr;
}

// A 1000 x 600 window filled by a SceneView of the sample scene: the design area is scaled by
// 0.78125 and letterboxed 18.75 units from the top and the bottom.
struct View {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{1000, 600}});
    Document doc;
    SceneView* view = nullptr;
    std::vector<std::string> activity;
    wb::TestDriver ui{win};

    View() {
        ctx.setAppleModifiers(false);
        doc.load(sampleScene());
        view = &win.root().add<SceneView>(doc);
        view->activity.connect([this](const std::string& s) { activity.push_back(s); });
        step();
    }
    void step() { ctx.update(1.0 / 60); }
    Node& node(const std::string& name) {
        Node* n = named(doc.scene().root(), name);
        REQUIRE(n);
        return *n;
    }
    // The centre of a node's rectangle in the window.
    wb::Vec2 centre(const std::string& name) {
        const wb::Rect r = view->designToView(nodeRect(node(name)));
        return {r.x + r.w / 2, r.y + r.h / 2};
    }
};

void checkRect(wb::Rect a, wb::Rect b) {
    CHECK(a.x == doctest::Approx(b.x).epsilon(1e-4));
    CHECK(a.y == doctest::Approx(b.y).epsilon(1e-4));
    CHECK(a.w == doctest::Approx(b.w).epsilon(1e-4));
    CHECK(a.h == doctest::Approx(b.h).epsilon(1e-4));
}

// The rectangle `w` is drawn in, in window units.
wb::Rect drawnRect(const wb::Widget& w) {
    const wb::Rect b = w.bounds();
    const wb::Vec2 a = w.mapToWindow({b.x, b.y});
    const wb::Vec2 z = w.mapToWindow({b.x + b.w, b.y + b.h});
    return {a.x, a.y, z.x - a.x, z.y - a.y};
}

void visit(Node& n, auto&& fn) {
    fn(n);
    for (auto& c : n.children) visit(*c, fn);
}

}  // namespace

TEST_CASE("SceneView fits the design area into the view, centred") {
    View v;
    CHECK(v.view->viewScale() == doctest::Approx(0.78125));
    checkRect(v.view->designToView(designRect), {0, 18.75f, 1000, 562.5f});
    const wb::Vec2 d = v.view->viewToDesign({500, 300});
    CHECK(d.x == doctest::Approx(640));
    CHECK(d.y == doctest::Approx(360));
}

TEST_CASE("SceneView builds a widget for every node where placeNode puts it") {
    View v;
    int count = 0;
    visit(v.doc.scene().root(), [&](Node& n) {
        CAPTURE(n.name);
        wb::Widget* w = v.view->widgetFor(n.id);
        REQUIRE(w);
        CHECK(w->typeName() == typeName(n.type));
        CHECK(w->tag() == n.tag);
        checkRect(drawnRect(*w), v.view->designToView(nodeRect(n)));
        ++count;
    });
    CHECK(count == 15);
    auto* title = dynamic_cast<wb::Label*>(v.view->widgetFor(v.node("Title").id));
    REQUIRE(title);
    CHECK(title->text() == "STARFALL");
    auto* volume = dynamic_cast<wb::Slider*>(v.view->widgetFor(v.node("Volume").id));
    REQUIRE(volume);
    CHECK(volume->value() == doctest::Approx(0.8));
    auto* full = dynamic_cast<wb::Checkbox*>(v.view->widgetFor(v.node("Fullscreen").id));
    REQUIRE(full);
    CHECK(full->checked());
    auto* name = dynamic_cast<wb::TextField*>(v.view->widgetFor(v.node("PlayerName").id));
    REQUIRE(name);
    CHECK(name->text() == "Player 1");
    // No texture resolver: the Image is there, at its size, showing nothing.
    auto* icon = dynamic_cast<wb::Image*>(v.view->widgetFor(v.node("Icon").id));
    REQUIRE(icon);
    CHECK(icon->texture() == wb::TextureId::Invalid);
}

TEST_CASE("SceneView rebuilds when the document changes") {
    View v;
    Node& quit = v.node("Quit");
    const NodeId id = quit.id;
    v.doc.setGeometry(id, {40, 200}, {100, 30});
    v.step();
    wb::Widget* w = v.view->widgetFor(id);
    REQUIRE(w);
    checkRect(drawnRect(*w), v.view->designToView(nodeRect(v.node("Quit"))));
    Node& play = v.node("Play");
    play.enabled = false;
    play.visible = true;
    v.doc.edited("Disable");
    v.step();
    CHECK_FALSE(v.view->widgetFor(play.id)->enabled());
    v.doc.remove({id});
    v.step();
    CHECK(v.view->widgetFor(id) == nullptr);
}

TEST_CASE("SceneView edit mode: a press selects and the scene widget does not react") {
    View v;
    auto* play = dynamic_cast<wb::Button*>(v.view->widgetFor(v.node("Play").id));
    REQUIRE(play);
    int clicks = 0;
    play->clicked.connect([&] { ++clicks; });
    v.ui.click(v.centre("Play"));
    CHECK(clicks == 0);
    CHECK(v.doc.selection() == std::vector<NodeId>{v.node("Play").id});
    CHECK(v.activity.empty());
    CHECK(v.doc.undo().count() == 0);  // a click without a drag edits nothing

    // Primary adds and toggles.
    v.ui.click(v.centre("Options"), {.mods = {.primary = true}});
    CHECK(v.doc.selection() == std::vector<NodeId>{v.node("Play").id, v.node("Options").id});
    v.ui.click(v.centre("Play"), {.mods = {.primary = true}});
    CHECK(v.doc.selection() == std::vector<NodeId>{v.node("Options").id});
    // A press on empty space clears it.
    v.ui.click(wb::Vec2{500, 590});
    CHECK(v.doc.selection().empty());
}

TEST_CASE("SceneView play mode: the scene widgets react and report activity") {
    View v;
    v.view->setPlay(true);
    v.step();
    auto* play = dynamic_cast<wb::Button*>(v.view->widgetFor(v.node("Play").id));
    REQUIRE(play);
    int clicks = 0;
    play->clicked.connect([&] { ++clicks; });
    v.ui.click(v.centre("Play"));
    CHECK(clicks == 1);
    REQUIRE(v.activity.size() == 1);
    CHECK(v.activity[0] == "Button 'Play' clicked");
    CHECK(v.doc.selection().empty());

    // A press at a quarter of the slider's track.
    const wb::Rect sr = v.view->designToView(nodeRect(v.node("Volume")));
    v.ui.click(wb::Vec2{sr.x + sr.w / 4, sr.y + sr.h / 2});
    REQUIRE(v.activity.size() == 2);
    CHECK(v.activity[1].starts_with("Slider 'Volume' 0."));
    CHECK(v.activity[1].size() == std::string("Slider 'Volume' 0.25").size());

    v.ui.click(v.centre("Fullscreen"));
    REQUIRE(v.activity.size() == 3);
    CHECK(v.activity[2] == "Checkbox 'Fullscreen' off");
    CHECK(v.doc.undo().count() == 0);
}

TEST_CASE("SceneView edit mode: a drag moves the node live and one undo restores it") {
    View v;
    v.view->setGrid(false);
    const NodeId id = v.node("Play").id;
    const wb::Vec2 from = v.centre("Play");
    v.ui.press(from);
    v.ui.moveTo(from + wb::Vec2{40, 0});
    v.ui.moveTo(from + wb::Vec2{78.125f, 15.625f});
    // Live: the node and its widget have moved, nothing is pushed yet.
    CHECK(v.doc.undo().count() == 0);
    CHECK(v.node("Play").offset.x == doctest::Approx(100));
    checkRect(drawnRect(*v.view->widgetFor(id)), v.view->designToView(nodeRect(v.node("Play"))));
    v.ui.release();
    CHECK(v.doc.undo().count() == 1);
    CHECK(v.node("Play").offset.x == doctest::Approx(100));
    CHECK(v.node("Play").offset.y == doctest::Approx(44));
    checkRect(drawnRect(*v.view->widgetFor(id)), v.view->designToView(nodeRect(v.node("Play"))));
    v.doc.undo().undo();
    v.step();
    CHECK(v.node("Play").offset == wb::Vec2{0, 24});
    checkRect(drawnRect(*v.view->widgetFor(id)), v.view->designToView(nodeRect(v.node("Play"))));
}

TEST_CASE("SceneView edit mode: a drag snaps to the grid, and Escape cancels a drag") {
    View v;
    const wb::Vec2 from = v.centre("Play");
    v.ui.press(from);
    v.ui.moveTo(from + wb::Vec2{5, 0});  // 6.4 design units: the edge snaps
    // The Play button's left edge is at 520 in design space; +6.4 snaps to 528. The drag was
    // horizontal, so the top edge (316, off the grid) stays.
    CHECK(nodeRect(v.node("Play")).x == doctest::Approx(528));
    CHECK(nodeRect(v.node("Play")).y == doctest::Approx(316));
    v.ui.key(Key::Escape);
    CHECK(v.node("Play").offset == wb::Vec2{0, 24});
    v.ui.moveTo(from + wb::Vec2{60, 0});
    v.ui.release();
    CHECK(v.node("Play").offset == wb::Vec2{0, 24});
    CHECK(v.doc.undo().count() == 0);
}

TEST_CASE("SceneView edit mode: dragging a handle resizes the selected node") {
    View v;
    v.view->setGrid(false);
    const NodeId id = v.node("Menu").id;
    v.doc.select({id});
    v.step();
    const wb::Rect before = nodeRect(v.node("Menu"));
    const wb::Rect r = v.view->designToView(before);
    const wb::Vec2 e{r.x + r.w, r.y + r.h / 2};
    v.ui.press(e);
    v.ui.moveTo(e + wb::Vec2{-1000, 0});
    v.ui.release();
    CHECK(v.doc.undo().count() == 1);
    const wb::Rect after = nodeRect(v.node("Menu"));
    CHECK(after.x == doctest::Approx(before.x));
    CHECK(after.w == doctest::Approx(8));
    CHECK(v.doc.selection() == std::vector<NodeId>{id});
}

TEST_CASE("SceneView edit mode: arrows nudge the selection and Delete removes it") {
    View v;
    v.ui.click(v.centre("Quit"));
    const NodeId id = v.node("Quit").id;
    REQUIRE(v.doc.selection() == std::vector<NodeId>{id});
    v.ui.key(Key::Right);
    CHECK(v.node("Quit").offset == wb::Vec2{1, 160});
    v.ui.shortcut("Shift+Down");
    CHECK(v.node("Quit").offset == wb::Vec2{1, 168});
    CHECK(v.doc.undo().count() == 2);
    v.ui.key(Key::Delete);
    CHECK(v.doc.scene().find(id) == nullptr);
    CHECK(v.view->widgetFor(id) == nullptr);
    v.doc.undo().undo();
    v.step();
    CHECK(v.view->widgetFor(id) != nullptr);
}

TEST_CASE("SceneView shows the resolver's icon/star texture in Image nodes") {
    View v;
    std::vector<std::string> asked;
    v.ctx.setTextureResolver([&](std::string_view name) -> std::optional<wb::TextureRef> {
        asked.emplace_back(name);
        if (name != "icon/star") return std::nullopt;
        return wb::TextureRef{.texture = wb::TextureId{7}, .textureSize = {64, 64}, .region = {}, .density = 1};
    });
    v.view->rebuild();
    v.step();
    auto* icon = dynamic_cast<wb::Image*>(v.view->widgetFor(v.node("Icon").id));
    REQUIRE(icon);
    CHECK(icon->texture() == wb::TextureId{7});
    checkRect(drawnRect(*icon), v.view->designToView(nodeRect(v.node("Icon"))));
    v.ctx.setTextureResolver({});
}

TEST_CASE("SceneView applies the scene theme to the scene widgets only") {
    View v;
    auto theme = std::make_shared<wb::Theme>(*wb::themes::light());
    v.view->setSceneTheme(theme);
    v.step();
    CHECK(&v.view->widgetFor(v.node("Play").id)->theme() == theme.get());
    CHECK(&v.view->theme() != theme.get());
}

TEST_CASE("SceneView edit mode: a grid-snapped drag of several nodes keeps their spacing") {
    View v;
    const NodeId icon = v.node("Icon").id;
    v.doc.setGeometry(icon, {3, 100}, {64, 64});
    auto box = std::make_unique<Node>();
    box->type = NodeType::Label;
    box->name = "Box";
    box->offset = {10, 200};
    box->size = {40, 40};
    const NodeId boxId = v.doc.add(v.doc.scene().root().id, 99, std::move(box));
    v.doc.select({icon, boxId});
    v.step();
    const wb::Vec2 from = v.centre("Icon");
    const wb::Vec2 to = from + wb::Vec2{5 * 0.78125f, 0};  // 5 design units
    v.ui.press(from);
    v.ui.moveTo(to);
    v.ui.release();
    // The icon's left edge snaps from 3 + 5 to 8; the box moves by the same 5 units.
    CHECK(v.node("Icon").offset.x == doctest::Approx(8));
    CHECK(v.node("Box").offset.x == doctest::Approx(15));
    CHECK(v.node("Icon").offset.y == doctest::Approx(100));
    CHECK(v.node("Box").offset.y == doctest::Approx(200));
    CHECK(v.doc.undo().count() == 3);
}

namespace {

// Whether `w` is one of the scene's widgets.
bool isSceneWidget(View& v, const wb::Widget* w) {
    bool found = false;
    visit(v.doc.scene().root(), [&](Node& n) { found = found || (w && v.view->widgetFor(n.id) == w); });
    return found;
}

}  // namespace

TEST_CASE("SceneView edit mode: keyboard focus never enters the scene widgets") {
    View v;
    v.ui.click(wb::Vec2{500, 590});  // empty space: focuses the view
    CHECK(v.win.focusedWidget() == v.view);
    for (int i = 0; i < 12; ++i) {
        v.ui.key(Key::Tab);
        CHECK_FALSE(isSceneWidget(v, v.win.focusedWidget()));
        v.ui.key(Key::Down);
        CHECK_FALSE(isSceneWidget(v, v.win.focusedWidget()));
    }

    // In play mode Tab reaches them.
    v.view->setPlay(true);
    v.step();
    bool reached = false;
    for (int i = 0; i < 12 && !reached; ++i) {
        v.ui.key(Key::Tab);
        reached = isSceneWidget(v, v.win.focusedWidget());
    }
    CHECK(reached);

    // Back in edit mode, focus moves from the scene widget to the view.
    REQUIRE(isSceneWidget(v, v.win.focusedWidget()));
    v.view->setPlay(false);
    v.step();
    CHECK(v.win.focusedWidget() == v.view);
}

TEST_CASE("SceneView play mode: a TextField reports its text once, on Enter or focus loss") {
    View v;
    v.view->setPlay(true);
    v.step();
    auto* field = dynamic_cast<wb::TextField*>(v.view->widgetFor(v.node("PlayerName").id));
    REQUIRE(field);
    v.ui.click(v.centre("PlayerName"));
    REQUIRE(v.win.focusedWidget() == field);
    v.ui.type("X");
    v.ui.type("Y");
    CHECK(v.activity.empty());
    v.ui.key(Key::Enter);
    REQUIRE(v.activity.size() == 1);
    CHECK(v.activity[0] == "TextField 'PlayerName' " + field->text());
    CHECK(field->text().find("XY") != std::string::npos);

    v.ui.type("Z");
    CHECK(v.activity.size() == 1);
    v.ui.click(v.centre("Play"));  // focus leaves the field
    REQUIRE(v.activity.size() == 3);
    CHECK(v.activity[1] == "TextField 'PlayerName' " + field->text());
    CHECK(v.activity[2] == "Button 'Play' clicked");
    // Focus coming back and leaving without an edit reports nothing.
    v.ui.click(v.centre("PlayerName"));
    v.ui.click(v.centre("Play"));
    CHECK(v.activity.size() == 4);
}

TEST_CASE("SceneView play mode: a TextField whose text did not change reports nothing") {
    View v;
    v.view->setPlay(true);
    v.step();
    v.ui.click(v.centre("PlayerName"));
    v.ui.key(Key::Enter);
    CHECK(v.activity.empty());
    // An edit taken back is none, for Enter and for the focus leaving.
    v.ui.type("X");
    v.ui.key(Key::Backspace);
    v.ui.key(Key::Enter);
    CHECK(v.activity.empty());
    v.ui.type("X");
    v.ui.key(Key::Backspace);
    v.ui.click(v.centre("Play"));
    CHECK(v.activity == std::vector<std::string>{"Button 'Play' clicked"});
}

TEST_CASE("SceneView play mode: text dragged out of a TextField is reported, and edits no document") {
    View v;
    const std::size_t entries = v.doc.undo().count();
    v.view->setPlay(true);
    v.step();
    auto* field = dynamic_cast<wb::TextField*>(v.view->widgetFor(v.node("PlayerName").id));
    REQUIRE(field);
    // A place that takes the text, and the focus from the field, before the field deletes it.
    v.view->widgetFor(v.node("Icon").id)
        ->setDropHandler({.over = [](const wb::DragEvent&) { return wb::DropAction::Move; },
                          .drop =
                              [&v](const wb::DragEvent&, wb::DropAction) {
                                  v.win.clearFocus();
                                  return true;
                              }});
    v.ui.click(v.centre("PlayerName"));
    field->selectAll();
    v.ui.wait(1);  // the next press is no double click
    const wb::Rect r = v.view->designToView(nodeRect(v.node("PlayerName")));
    v.ui.drag(wb::Vec2{r.x + 20, r.y + r.h / 2}, v.centre("Icon"));
    v.step();
    REQUIRE(field->text().empty());
    CHECK(v.activity == std::vector<std::string>{"TextField 'PlayerName' "});
    CHECK(v.doc.undo().count() == entries);
    CHECK(v.node("PlayerName").text == "Player 1");
}

TEST_CASE("SceneView play mode: a screen reader's text for a TextField is reported at once") {
    struct Bridge : wb::AccessibilityBridge {
        void accessibilityEvents(wb::AccessTree&, std::span<const wb::AccessEvent>) override {}
    } bridge;
    View v;
    v.ctx.setAccessibilityBridge(&bridge);
    v.ctx.setScreenReaderActive(true);
    v.view->setPlay(true);
    v.step();
    const wb::Widget& field = *v.view->widgetFor(v.node("PlayerName").id);
    const auto setText = [&](std::string text) {
        wb::AccessArgs args;
        args.text = std::move(text);
        REQUIRE(v.ctx.requestAccessibilityAction(wb::AccessNodeId{field.serial(), 0}, wb::AccessAction::SetText, args));
        v.step();
        v.step();
    };
    setText("Mole");
    CHECK(v.activity == std::vector<std::string>{"TextField 'PlayerName' Mole"});
    setText("Mole");
    CHECK(v.activity.size() == 1);
    CHECK(v.node("PlayerName").text == "Player 1");  // the scene keeps its own
    v.ctx.setAccessibilityBridge(nullptr);
}
