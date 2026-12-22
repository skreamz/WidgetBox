// NumberField's expression filter, read-only NumberField and ComboBox, and the library's search
// fields asking for a search keyboard.
#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/input_filter.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::Key;
using wb::PointerAction;
using wb::PointerType;

wb::Modifiers ctrl() { return {.ctrl = true}; }

// Opens the accessibility entry points; adds no state.
struct OpenNumber : wb::NumberField {
    using NumberField::describeAccessibility;
    using NumberField::performAccessibilityAction;
};
struct OpenCombo : wb::ComboBox {
    explicit OpenCombo(std::vector<std::string> items) : ComboBox(std::move(items)) {}
    using ComboBox::describeAccessibility;
    using ComboBox::performAccessibilityAction;
};

struct Base {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Column& col = win.root().add<wb::Column>();

    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Mouse, p, 0, 0});
        ctx.update(0);
    }
    void drag(wb::Vec2 from, float dx) {
        ptr(PointerAction::Down, from);
        ptr(PointerAction::Move, {from.x + dx * 0.5f, from.y});
        ptr(PointerAction::Move, {from.x + dx, from.y});
        ptr(PointerAction::Up, {from.x + dx, from.y});
        ctx.update(1);  // past the double-click interval
    }
    void wheel(wb::Vec2 at) {
        ctx.queueEvent(win.id(), wb::ScrollEvent{at, {0, 1}});
        ctx.update(0);
    }
};

struct NumberFixture : Base {
    OpenNumber& nf = col.add<OpenNumber>();
    wb::DragLabel& label = col.add<wb::DragLabel>("X", &nf);
    wb::Button& other = col.add<wb::Button>("other");
    int begun = 0, values = 0, rejections = 0;

    NumberFixture() {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        nf.layout().crossAlign = wb::Align::Start;
        label.layout().crossAlign = wb::Align::Start;
        nf.setValue(5);
        nf.onEditBegun([this] { ++begun; }).onValueChanged([this](double) { ++values; });
        nf.rejected.connect([this] { ++rejections; });
        ctx.update(0);
    }
    wb::Vec2 fieldAt() const { return {nf.bounds().x + 20, nf.bounds().center().y}; }
    wb::Vec2 labelAt() const { return label.bounds().center(); }
    void focusAll() {
        nf.focus();
        ctx.update(0);
        REQUIRE(nf.hasFocus());
        nf.selectAll();
    }
};

struct ComboFixture : Base {
    OpenCombo& cb = col.add<OpenCombo>(std::vector<std::string>{"Low", "Medium", "High"});
    wb::Button& other = col.add<wb::Button>("other");
    std::vector<std::string> log;

    ComboFixture() {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        cb.layout().crossAlign = wb::Align::Start;
        cb.setText("Medium");
        cb.onItemChosen([this](std::size_t i) { log.push_back("chosen:" + std::to_string(i)); })
            .onCommit([this](const std::string& s) { log.push_back("commit:" + s); });
        ctx.update(0);
    }
    wb::Vec2 arrowPoint() const {
        const wb::Rect b = cb.bounds();
        return {b.x + b.w - cb.style().padding.right - wb::ComboBox::kArrowWidth * 0.5f, b.center().y};
    }
    void focusField() {
        cb.focus();
        ctx.update(0);
        REQUIRE(cb.hasFocus());
    }
};

}  // namespace

TEST_CASE("a NumberField refuses a letter and takes an expression, committed as before") {
    NumberFixture f;
    f.focusAll();
    f.type("a");
    CHECK(f.nf.text() == "5");
    CHECK(f.rejections == 1);
    f.type("2*(3 + 1)");
    CHECK(f.nf.text() == "2*(3 + 1)");
    CHECK(f.rejections == 1);
    f.key(Key::Enter);
    CHECK(f.nf.value() == 8);
    CHECK(f.begun == 1);
    // An exponent and a comma decimal; a paste keeps only the expression characters.
    f.nf.selectAll();
    f.type("1,5e2");
    f.key(Key::Enter);
    CHECK(f.nf.value() == 150);
    f.nf.selectAll();
    f.type("1x2");
    CHECK(f.nf.text() == "12");
    CHECK(f.rejections == 2);
    f.key(Key::Enter);
    CHECK(f.nf.value() == 12);
}

TEST_CASE("an app's filter narrows NumberField's, and its validator applies on top") {
    NumberFixture f;
    f.nf.setInputFilter(wb::InputFilter::digits());
    f.nf.setValidator([](std::string_view t) { return t.size() <= 2; });
    f.focusAll();
    f.type("a");  // refused by NumberField's own filter
    f.type("*");  // passes NumberField's, refused by the app's
    CHECK(f.nf.text() == "5");
    CHECK(f.rejections == 2);
    f.type("42");
    CHECK(f.nf.text() == "42");
    f.type("7");  // the validator refuses a third character
    CHECK(f.nf.text() == "42");
    CHECK(f.rejections == 3);
    f.key(Key::Enter);
    CHECK(f.nf.value() == 42);
}

TEST_CASE("a read-only NumberField is not scrubbed by its own drag or a DragLabel's") {
    NumberFixture f;
    f.nf.setReadOnly(true);
    f.drag(f.fieldAt(), 60);
    CHECK(f.nf.value() == 5);
    f.drag(f.labelAt(), 60);
    CHECK(f.nf.value() == 5);
    CHECK(f.begun == 0);
    CHECK(f.values == 0);
    CHECK(f.nf.cursor() == wb::PlatformBackend::Cursor::IBeam);
    CHECK(f.label.cursor() == wb::PlatformBackend::Cursor::Arrow);
    // A scrub from code is refused too (hosts drive their own handles through it).
    f.nf.beginScrub();
    f.nf.scrubBy(100, {});
    f.nf.endScrub(true);
    CHECK(f.nf.value() == 5);
    CHECK(f.begun == 0);
    // Editable again: the label scrubs.
    f.nf.setReadOnly(false);
    f.drag(f.labelAt(), 60);
    CHECK(f.nf.value() != 5);
}

TEST_CASE("a read-only NumberField ignores the step keys, the wheel and Increment") {
    NumberFixture f;
    f.nf.setReadOnly(true);
    f.focusAll();
    for (Key k : {Key::Up, Key::Down, Key::PageUp, Key::PageDown}) f.key(k);
    f.wheel(f.fieldAt());
    CHECK(f.nf.value() == 5);
    wb::AccessInfo info;
    f.nf.describeAccessibility(info);
    CHECK_FALSE(info.actions.has(wb::AccessAction::Increment));
    CHECK_FALSE(info.actions.has(wb::AccessAction::Decrement));
    CHECK_FALSE(f.nf.performAccessibilityAction(wb::AccessAction::Increment, {}));
    CHECK_FALSE(f.nf.performAccessibilityAction(wb::AccessAction::Decrement, {}));
    CHECK(f.nf.value() == 5);
    CHECK(f.begun == 0);
}

TEST_CASE("a read-only NumberField keeps focus, selection and copy, and drops an earlier entry") {
    NumberFixture f;
    f.focusAll();
    f.type("9");  // typed while editable, not yet committed
    REQUIRE(f.nf.text() == "9");
    f.nf.setReadOnly(true);
    f.type("1");
    CHECK(f.nf.text() == "9");
    f.nf.selectAll();
    f.key(Key::C, ctrl());
    CHECK(f.platform.clipboard == "9");
    f.key(Key::Enter);  // the commit drops the entry
    CHECK(f.nf.value() == 5);
    CHECK(f.nf.text() == "5");
    CHECK(f.begun == 0);
    // A click on an unfocused read-only field focuses it, as on a TextField.
    f.other.focus();
    f.ctx.update(0);
    f.ptr(PointerAction::Down, f.fieldAt());
    f.ptr(PointerAction::Up, f.fieldAt());
    CHECK(f.nf.hasFocus());
    // setValue from code still applies.
    f.nf.setValue(7);
    CHECK(f.nf.text() == "7");
}

TEST_CASE("a read-only ComboBox does not open from the arrow, the keys or Expand") {
    ComboFixture f;
    f.cb.setReadOnly(true);
    f.ptr(PointerAction::Down, f.arrowPoint());
    f.ptr(PointerAction::Up, f.arrowPoint());
    CHECK_FALSE(f.cb.isOpen());
    f.focusField();
    f.key(Key::F4);
    f.key(Key::Down, {.alt = true});
    f.key(Key::Down);
    f.key(Key::Up);
    f.wheel(f.cb.bounds().center());
    CHECK_FALSE(f.cb.isOpen());
    f.cb.open();
    CHECK_FALSE(f.cb.isOpen());
    wb::AccessInfo info;
    f.cb.describeAccessibility(info);
    CHECK_FALSE(info.actions.has(wb::AccessAction::Expand));
    CHECK_FALSE(f.cb.performAccessibilityAction(wb::AccessAction::Expand, {}));
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.cb.text() == "Medium");
    CHECK(f.log.empty());
    // Selection and copy work.
    f.cb.selectAll();
    f.key(Key::C, ctrl());
    CHECK(f.platform.clipboard == "Medium");
}

TEST_CASE("a ComboBox made read-only with its list open chooses nothing") {
    ComboFixture f;
    f.focusField();
    f.key(Key::Down);  // opens with Medium highlighted
    REQUIRE(f.cb.isOpen());
    f.key(Key::Down);  // High
    f.cb.setReadOnly(true);
    f.key(Key::Enter);
    CHECK(f.cb.text() == "Medium");
    CHECK(f.log.empty());
}

TEST_CASE("a ComboBox made read-only drops an entry typed before at its commit") {
    ComboFixture f;
    f.focusField();
    f.cb.selectAll();
    f.type("Ultra");
    REQUIRE(f.cb.text() == "Ultra");
    f.key(Key::Escape);  // closes the filtered list, if any
    f.cb.setReadOnly(true);
    f.other.focus();
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.cb.text() == "Medium");
    CHECK(f.log.empty());
}

TEST_CASE("the property grid's search field and the find bar's find field ask for a search keyboard") {
    Base b;
    auto& grid = b.col.add<wb::PropertyGrid>();
    auto& edit = b.col.add<wb::TextEdit>("some text");
    b.ctx.update(0);
    auto* search = grid.children().empty() ? nullptr : dynamic_cast<wb::TextField*>(grid.children().front().get());
    REQUIRE(search);
    CHECK(search->textInputOptions().kind == wb::TextInputKind::Search);
    edit.openFind(true);
    b.ctx.update(0);
    REQUIRE(edit.findBar());
    CHECK(edit.findBar()->findField().textInputOptions().kind == wb::TextInputKind::Search);
    CHECK(edit.findBar()->replaceField().textInputOptions().kind == wb::TextInputKind::Text);
}

TEST_CASE("a read-only ComboBox lets F4 and Alt+Down bubble") {
    ComboFixture f;
    f.cb.setReadOnly(true);
    f.focusField();
    CHECK_FALSE(f.cb.handleEvent(wb::KeyEvent{Key::F4, true, false, {}}));
    CHECK_FALSE(f.cb.handleEvent(wb::KeyEvent{Key::Down, true, false, {.alt = true}}));
    CHECK_FALSE(f.cb.isOpen());
    f.cb.setReadOnly(false);
    CHECK(f.cb.handleEvent(wb::KeyEvent{Key::F4, true, false, {}}));  // editable: consumed, opens
    CHECK(f.cb.isOpen());
}

TEST_CASE("NumberField honours the keyboard hints, defaulting to the Number kind") {
    NumberFixture f;
    f.nf.setRange(0, 100);
    wb::TextInputOptions o = f.nf.textInputOptions();
    CHECK(o.kind == wb::TextInputKind::Number);
    CHECK_FALSE(o.autocorrect);
    CHECK(o.returnKey == wb::ReturnKey::Default);
    f.nf.setReturnAction(wb::ReturnAction::Next);
    CHECK(f.nf.textInputOptions().returnKey == wb::ReturnKey::Next);  // the action's hint
    f.nf.setReturnKey(wb::ReturnKey::Done);
    f.nf.setCapitalization(wb::Capitalization::Off);
    f.nf.setAutocorrect(true);
    o = f.nf.textInputOptions();
    CHECK(o.returnKey == wb::ReturnKey::Done);
    CHECK(o.capitalization == wb::Capitalization::Off);
    CHECK(o.autocorrect);
    CHECK(o.kind == wb::TextInputKind::Number);
    f.nf.setInputKind(wb::TextInputKind::Phone);
    CHECK(f.nf.textInputOptions().kind == wb::TextInputKind::Phone);
    // A negative range: ordinary text by default.
    NumberFixture g;
    CHECK(g.nf.textInputOptions().kind == wb::TextInputKind::Text);
}
