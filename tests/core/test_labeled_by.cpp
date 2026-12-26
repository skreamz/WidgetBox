#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "recording_access_bridge.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/screen_stack.hpp"
#include "widgetbox/widgets.hpp"

// The label link: Widget::setLabeledBy names a control after another widget.

namespace {

using Kind = wb::AccessEvent::Kind;

wb::AccessNodeId idOf(const wb::Widget& w) { return {w.serial(), 0}; }

wb::AccessInfo describe(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info;
}

std::string nameOf(const wb::Widget& w) { return describe(w).name; }

struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::test::RecordingAccessBridge bridge;

    // Declared last, so gone before the Context: the Context must not call it any more.
    ~Fixture() { ctx.setAccessibilityBridge(nullptr); }
    void frame() {
        ctx.update(0);
        ctx.render();
    }
    // An active reader, settled, with no event recorded yet.
    void activate() {
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        frame();
        frame();
        bridge.clear();
    }
    std::string treeName(const wb::Widget& w) {
        const wb::AccessNode* n = ctx.accessibilityTree()->node(idOf(w));
        return n ? n->info.name : "(no node)";
    }
};

}  // namespace

TEST_CASE("labeled by names the control after its label") {
    Fixture f;
    auto& label = f.col.add<wb::Label>("Volume");
    auto& slider = f.col.add<wb::Slider>();
    CHECK(slider.labeledBy() == nullptr);
    CHECK_FALSE(describe(slider).labeledBy.has_value());
    slider.setLabeledBy(&label);
    CHECK(slider.labeledBy() == &label);
    const wb::AccessInfo info = describe(slider);
    CHECK(info.name == "Volume");
    CHECK(info.role == wb::AccessRole::Slider);
    CHECK(info.labeledBy == wb::AccessNodeId{label.serial(), 0});
    CHECK_FALSE(describe(label).labeledBy.has_value());

    f.activate();
    CHECK(f.treeName(slider) == "Volume");
    label.setText("Loudness");
    f.frame();
    CHECK(f.treeName(slider) == "Loudness");
    CHECK(f.bridge.count(Kind::NodeChanged, idOf(slider)) == 1);
}

TEST_CASE("labeled by is told to the bridge when only the link changes") {
    Fixture f;
    auto& first = f.col.add<wb::Label>("Volume");
    auto& second = f.col.add<wb::Label>("Volume");
    auto& slider = f.col.add<wb::Slider>();
    slider.setLabeledBy(&first);
    f.activate();
    slider.setLabeledBy(&second);
    f.frame();
    CHECK(f.bridge.count(Kind::NodeChanged, idOf(slider)) == 1);
    CHECK(f.ctx.accessibilityTree()->node(idOf(slider))->info.labeledBy == idOf(second));
    // The same label again is no change, and an unlink is one.
    f.bridge.clear();
    slider.setLabeledBy(&second);
    f.frame();
    CHECK(f.bridge.events.empty());
    slider.setLabeledBy(nullptr);
    f.frame();
    CHECK(f.bridge.count(Kind::NodeChanged, idOf(slider)) == 1);
    CHECK_FALSE(f.ctx.accessibilityTree()->node(idOf(slider))->info.labeledBy.has_value());
    CHECK(f.treeName(slider).empty());
}

TEST_CASE("labeled by order") {
    Fixture f;
    auto& label = f.col.add<wb::Label>("Volume");
    auto& check = f.col.add<wb::Checkbox>("Own text");
    CHECK(nameOf(check) == "Own text");
    check.setLabeledBy(&label);
    CHECK(nameOf(check) == "Volume");  // over the widget's own text
    check.setLabel("Own label");
    CHECK(nameOf(check) == "Volume");  // and its label()
    check.setAccessibleName("X");
    CHECK(nameOf(check) == "X");
    // The description points at the label only while the name is the label's.
    CHECK_FALSE(describe(check).labeledBy.has_value());
    CHECK(check.labeledBy() == &label);
    check.setAccessibleName("");
    CHECK(nameOf(check) == "Volume");
    CHECK(describe(check).labeledBy == idOf(label));
    label.setText("");
    CHECK(nameOf(check) == "Own label");  // an empty name names nothing
    CHECK_FALSE(describe(check).labeledBy.has_value());
    CHECK(check.labeledBy() == &label);
    label.setText("Loudness");
    CHECK(nameOf(check) == "Loudness");
    CHECK(describe(check).labeledBy == idOf(label));
}

TEST_CASE("labeled by keeps the other overrides") {
    Fixture f;
    auto& label = f.col.add<wb::Label>("Volume");
    auto& check = f.col.add<wb::Checkbox>("Own text");
    check.setAccessibleDescription("How loud");
    check.setAccessibleRole(wb::AccessRole::Switch);
    check.setLabeledBy(&label);
    check.setLabeledBy(nullptr);
    CHECK(describe(check).description == "How loud");
    CHECK(describe(check).role == wb::AccessRole::Switch);
    check.setLabeledBy(&label);
    check.setAccessibleDescription("");
    check.setAccessibleRole(std::nullopt);
    check.setAccessibleName("X");
    check.setAccessibleName("");
    CHECK(check.labeledBy() == &label);
    CHECK(nameOf(check) == "Volume");
}

TEST_CASE("labeled by uses the label's accessible name") {
    Fixture f;
    auto& label = f.col.add<wb::Label>("Vol.");
    auto& slider = f.col.add<wb::Slider>();
    slider.setLabeledBy(&label);
    label.setAccessibleName("Volume");
    CHECK(nameOf(slider) == "Volume");
    label.setAccessibleName("");
    CHECK(nameOf(slider) == "Vol.");
}

TEST_CASE("labeled by is one step") {
    Fixture f;
    auto& a = f.col.add<wb::Checkbox>("A");
    auto& b = f.col.add<wb::Checkbox>("B");
    auto& c = f.col.add<wb::Checkbox>("C");
    a.setLabeledBy(&b);
    b.setLabeledBy(&a);
    c.setLabeledBy(&a);
    CHECK(nameOf(a) == "B");
    CHECK(nameOf(b) == "A");
    CHECK(nameOf(c) == "A");  // a's own name, not a's label's
    a.notifyAccessibilityChanged();  // nor does a change go round
    a.setLabeledBy(nullptr);
    a.setLabeledBy(&a);
    CHECK(a.labeledBy() == nullptr);
    CHECK(nameOf(a) == "A");

    // A widget that is named after another through its own description, too.
    auto& stack = f.col.add<wb::ScreenStack>();
    auto& screen = stack.push<wb::Column>();
    screen.setLabeledBy(&stack);
    CHECK(nameOf(stack) == "Screens");
    CHECK(nameOf(screen) == "Screens");
}

TEST_CASE("labeled by is cleared with the label") {
    Fixture f;
    auto& label = f.col.add<wb::Label>("Volume");
    auto& check = f.col.add<wb::Checkbox>("Own text");
    check.setLabeledBy(&label);
    f.activate();
    SUBCASE("the label goes first") {
        label.remove(wb::Transition::Immediate);
        CHECK(check.labeledBy() == nullptr);
        CHECK(nameOf(check) == "Own text");
        CHECK_FALSE(describe(check).labeledBy.has_value());
        f.frame();
        CHECK(f.treeName(check) == "Own text");
    }
    SUBCASE("the control goes first") {
        check.remove(wb::Transition::Immediate);
        label.setText("Loudness");
        label.setAccessibleName("Level");
        f.frame();
        label.remove(wb::Transition::Immediate);
        f.frame();
        CHECK(f.col.children().empty());
    }
    SUBCASE("both go with their parent") {
        f.col.remove(wb::Transition::Immediate);
        f.frame();
        CHECK(f.win.root().children().empty());
    }
    SUBCASE("null clears") {
        check.setLabeledBy(nullptr);
        CHECK(check.labeledBy() == nullptr);
        CHECK(nameOf(check) == "Own text");
        label.remove(wb::Transition::Immediate);
        CHECK(check.labeledBy() == nullptr);
    }
    SUBCASE("a replaced label no longer clears it") {
        auto& other = f.col.add<wb::Label>("Loudness");
        check.setLabeledBy(&other);
        label.remove(wb::Transition::Immediate);
        CHECK(check.labeledBy() == &other);
        CHECK(nameOf(check) == "Loudness");
    }
}

TEST_CASE("labeled by a label in no window") {
    Fixture f;
    auto label = std::make_unique<wb::Label>("Volume");
    auto& check = f.col.add<wb::Checkbox>("Own text");
    check.setLabeledBy(label.get());
    f.activate();
    CHECK(f.treeName(check) == "Volume");
    CHECK(f.ctx.accessibilityTree()->node(idOf(check))->info.labeledBy == idOf(*label));
    // Nothing repaints for it: the control's window hears of each change.
    label->setText("Loudness");
    f.frame();
    CHECK(f.treeName(check) == "Loudness");
    label->setLabel("Level");
    f.frame();
    CHECK(f.treeName(check) == "Level");
    label->setAccessibleName("Gain");
    f.frame();
    CHECK(f.treeName(check) == "Gain");
    // Deleted by its owner, which emits no `destroyed`.
    label.reset();
    CHECK(check.labeledBy() == nullptr);
    CHECK(nameOf(check) == "Own text");
    f.frame();
    CHECK(f.treeName(check) == "Own text");
    auto next = std::make_unique<wb::Label>("Next");
    check.setLabeledBy(next.get());
    CHECK(check.labeledBy() == next.get());
    CHECK(nameOf(check) == "Next");
}

TEST_CASE("labeled by a label in another window") {
    Fixture f;
    auto& check = f.col.add<wb::Checkbox>("Own text");
    wb::Window& other = f.ctx.createWindow({.title = "Other", .size{200, 100}});
    auto& label = other.root().add<wb::Label>("Volume");
    check.setLabeledBy(&label);
    f.activate();
    CHECK(f.treeName(check) == "Volume");
    label.setText("Loudness");
    f.frame();
    CHECK(f.treeName(check) == "Loudness");
    label.setAccessibleName("Level");  // repaints nothing
    f.frame();
    CHECK(f.treeName(check) == "Level");
    f.ctx.destroyWindow(other);
    CHECK(check.labeledBy() == nullptr);
    f.frame();
    CHECK(f.treeName(check) == "Own text");
}

TEST_CASE("labeled by a hidden label") {
    Fixture f;
    auto& label = f.col.add<wb::Label>("Volume");
    auto& slider = f.col.add<wb::Slider>();
    slider.setLabeledBy(&label);
    SUBCASE("not visible") { label.setVisible(false); }
    SUBCASE("hidden from screen readers") { label.setAccessibilityHidden(true); }
    f.activate();
    CHECK(f.ctx.accessibilityTree()->node(idOf(label)) == nullptr);
    CHECK(f.treeName(slider) == "Volume");
    label.setText("Loudness");
    f.frame();
    CHECK(f.treeName(slider) == "Loudness");
    label.setAccessibleName("Level");
    f.frame();
    CHECK(f.treeName(slider) == "Level");
    CHECK(f.bridge.count(Kind::NodeChanged, idOf(slider)) == 2);
}

TEST_CASE("labeled by survives moving") {
    Fixture f;
    auto& row = f.col.add<wb::Row>();
    auto& label = f.col.add<wb::Label>("Volume");
    auto& slider = f.col.add<wb::Slider>();
    slider.setLabeledBy(&label);
    f.activate();
    label.moveTo(row);
    f.frame();
    CHECK(slider.labeledBy() == &label);
    CHECK(f.treeName(slider) == "Volume");
    slider.moveTo(row);
    f.frame();
    CHECK(slider.labeledBy() == &label);
    CHECK(f.treeName(slider) == "Volume");
    // To another window, one after the other.
    wb::Window& other = f.ctx.createWindow({.title = "Other", .size{200, 100}});
    slider.moveTo(other.root());
    label.setText("Loudness");
    f.frame();
    CHECK(f.treeName(slider) == "Loudness");
    label.moveTo(other.root());
    f.frame();
    CHECK(slider.labeledBy() == &label);
    CHECK(f.treeName(slider) == "Loudness");
}

TEST_CASE("labeled by names what is named after the control") {
    Fixture f;
    auto& label = f.col.add<wb::Label>("Quality");
    auto& choice = f.col.add<wb::Dropdown>();
    choice.setLabeledBy(&label);
    auto& popup = f.win.overlay().add<wb::Popup>();
    popup.open(choice);
    CHECK(nameOf(popup) == "Quality");
    choice.setLabel("Own label");
    CHECK(nameOf(popup) == "Quality");
    label.setText("");
    CHECK(nameOf(popup) == "Own label");
    label.setText("Quality");
    choice.setAccessibleName("X");
    CHECK(nameOf(popup) == "X");
}

TEST_CASE("labeled by makes an image more than decoration") {
    Fixture f;
    auto& label = f.col.add<wb::Label>("The map");
    auto& image = f.col.add<wb::Image>(wb::TextureId{}, wb::Size{10, 10});
    CHECK(describe(image).role == wb::AccessRole::Generic);
    image.setLabeledBy(&label);
    CHECK(describe(image).role == wb::AccessRole::Image);
    CHECK(nameOf(image) == "The map");
    label.setText("");  // names nothing: decoration again, and no node
    CHECK(describe(image).role == wb::AccessRole::Generic);
    f.activate();
    CHECK(f.ctx.accessibilityTree()->node(idOf(image)) == nullptr);
    label.setText("The map");
    f.frame();
    CHECK(f.treeName(image) == "The map");
}

TEST_CASE("drag label names its field") {
    Fixture f;
    auto& number = f.col.add<wb::NumberField>();
    auto& other = f.col.add<wb::NumberField>();
    auto& title = f.col.add<wb::Label>("Title");
    SUBCASE("it follows its target") {
        auto& drag = f.col.add<wb::DragLabel>("Value", &number);
        CHECK(number.labeledBy() == &drag);
        CHECK(nameOf(number) == "Value");
        drag.setTarget(&other);
        CHECK(number.labeledBy() == nullptr);
        CHECK(nameOf(number).empty());
        CHECK(other.labeledBy() == &drag);
        CHECK(nameOf(other) == "Value");
        drag.setTarget(nullptr);
        CHECK(other.labeledBy() == nullptr);
        drag.setTarget(&number);
        drag.remove(wb::Transition::Immediate);
        CHECK(number.labeledBy() == nullptr);
    }
    SUBCASE("the app's own name") {  // as a ColorPicker's channels: "R" beside a field named "Red"
        auto& drag = f.col.add<wb::DragLabel>("R", &number);
        CHECK(describe(number).labeledBy == idOf(drag));
        number.setAccessibleName("Red");
        CHECK(nameOf(number) == "Red");
        CHECK_FALSE(describe(number).labeledBy.has_value());
        CHECK(number.labeledBy() == &drag);
        number.setAccessibleName("");
        CHECK(nameOf(number) == "R");
        CHECK(describe(number).labeledBy == idOf(drag));
    }
    SUBCASE("a target in no window, deleted by its owner") {  // which emits no `destroyed`
        std::optional<wb::NumberField> loose(std::in_place);
        auto& drag = f.col.add<wb::DragLabel>("Value", &*loose);
        CHECK(drag.target() == &*loose);
        CHECK(drag.cursor() == wb::PlatformBackend::Cursor::ResizeH);
        loose.reset();
        CHECK(drag.target() == nullptr);
        CHECK(drag.cursor() == wb::PlatformBackend::Cursor::Arrow);
        SUBCASE("then no target") {
            drag.setTarget(nullptr);
            CHECK(drag.target() == nullptr);
        }
        SUBCASE("then another") {
            drag.setTarget(&other);
            CHECK(drag.target() == &other);
            CHECK(other.labeledBy() == &drag);
        }
        SUBCASE("then a new one at the same address") {
            loose.emplace();
            drag.setTarget(&*loose);
            CHECK(drag.target() == &*loose);
            CHECK(loose->labeledBy() == &drag);
        }
    }
    SUBCASE("the app's own link, set before") {
        number.setLabeledBy(&title);
        auto& drag = f.col.add<wb::DragLabel>("Value", &number);
        CHECK(nameOf(number) == "Title");
        drag.setTarget(&other);
        CHECK(number.labeledBy() == &title);
    }
    SUBCASE("the app's own link, set after") {
        auto& drag = f.col.add<wb::DragLabel>("Value", &number);
        number.setLabeledBy(&title);
        CHECK(nameOf(number) == "Title");
        drag.setTarget(&other);
        CHECK(number.labeledBy() == &title);
        CHECK(nameOf(other) == "Value");
    }
}
