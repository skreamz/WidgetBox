// Context::setRegion in the widgets: numbers, sizes, dates and calendars, set before and while they
// show, and what must keep the point: everything saved or read back.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "own_text.hpp"
#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "touch_selection.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/calendar.hpp"
#include "widgetbox/color_picker.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/date_field.hpp"
#include "widgetbox/date_time.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/file_dialog.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/property.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/region.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/undo.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::Date;
using wb::Key;
using wb::PointerAction;
using wb::PropertyDesc;
using wb::PropertyType;
using wb::PropertyValue;
using wb::Region;
using wb::StringId;
using wb::Strings;

using Texts = std::vector<std::string>;

const std::string kArabicPoint = "\u066b";  // two bytes

const Region kComma{.decimalSeparator = ","};
const Region kArabic{.decimalSeparator = "\u066b", .groupSeparator = "\u066c"};
const Region kGerman{.decimalSeparator = ",", .groupSeparator = ".", .dateFormat = "DD.MM.YYYY"};

void put(Strings& s, StringId id, std::string text) { CHECK_FALSE(s.set(id, std::move(text))); }

template <class T>
void collect(const wb::Widget& w, std::vector<T*>& out) {
    for (const auto& c : w.children()) {
        if (auto* t = dynamic_cast<T*>(c.get())) out.push_back(t);
        collect(*c, out);
    }
}
template <class T>
std::vector<T*> all(const wb::Widget& w) {
    std::vector<T*> out;
    collect(w, out);
    return out;
}

// Records what was shaped: the mono test font draws every glyph as the same quad.
struct SpyFont : wb::MonoTestFont {
    std::set<std::string>* shaped;
    explicit SpyFont(std::set<std::string>* log) : shaped(log) {}
    wb::GlyphRun shape(std::string_view t, std::string_view family, float size, float scale,
                       const wb::TextOptions& o) override {
        shaped->emplace(t);
        return MonoTestFont::shape(t, family, size, scale, o);
    }
};

// The process-wide names, English again after the test.
struct Names {
    ~Names() { wb::setDateNames({}); }
    static wb::DateNames polish() {
        wb::DateNames n;
        n.months[4] = "maj";
        n.months[11] = "grudzie\u0144";
        n.monthsInDate[4] = "maja";
        n.monthsInDate[11] = "grudnia";
        n.weekdays[1] = "wtorek";
        n.weekdaysShort[0] = "pon";
        n.weekdaysShort[6] = "nie";
        n.amPm = {"rano", "wieczorem"};
        return n;
    }
};

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{900, 900}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::test::RecordingAccessBridge bridge;

    Fixture() {
        ctx.setPlatform(&platform);
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        ctx.setAppleModifiers(false);
        frame();
    }
    ~Fixture() {
        ctx.setAccessibilityBridge(nullptr);
        ctx.setPlatform(nullptr);
    }
    void frame() {
        ctx.update(0);
        ctx.render();
    }
    void set(Region r) {
        ctx.setRegion(std::move(r));
        frame();
    }
    void set(Strings s) {
        ctx.setStrings(std::move(s));
        frame();
    }
    void key(Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, {}});
        frame();
    }
    void type(std::string text) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(text)});
        frame();
    }
    void compose(std::string text) {
        ctx.queueEvent(win.id(), wb::TextEditingEvent{std::move(text), -1, -1});
        frame();
    }
    void shortcut(Key k, bool shift = false) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {.shift = shift, .ctrl = true}});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, {.shift = shift, .ctrl = true}});
        frame();
    }
    void touch(PointerAction a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Touch, p, 0, 1});
        frame();
    }
    void tapBarItem(std::string_view label) {
        for (const auto& c : win.overlay().children()) {
            auto* bar = dynamic_cast<wb::detail::EditBar*>(c.get());
            if (!bar || !bar->isOpen()) continue;
            const auto items = bar->itemLabels();
            const auto it = std::find(items.begin(), items.end(), label);
            REQUIRE(it != items.end());
            const wb::Vec2 at = bar->itemRect(static_cast<std::size_t>(it - items.begin())).center();
            touch(PointerAction::Down, at);
            touch(PointerAction::Up, at);
            return;
        }
        FAIL("no edit bar");
    }
    // Select All, then Paste, in the bar that a held finger opens.
    void pasteFromBar(wb::TextField& t, std::string text) {
        platform.clipboard = std::move(text);
        t.setSelection(0, 0);
        const wb::Vec2 at{t.bounds().x + 12, t.bounds().y + 9};
        touch(PointerAction::Down, at);
        ctx.update(0.6);
        touch(PointerAction::Up, at);
        if (t.selectedText() != t.text()) tapBarItem("Select All");
        tapBarItem("Paste");
    }
    void setText(const wb::Widget& w, std::string text) {
        wb::AccessArgs args;
        args.text = std::move(text);
        REQUIRE(ctx.requestAccessibilityAction({w.serial(), 0}, wb::AccessAction::SetText, args));
        frame();
        frame();
    }
    // The whole text typed anew.
    void retype(wb::TextField& t, const std::string& text) {
        t.focus();
        t.selectAll();
        key(Key::Backspace);
        type(text);
    }
    void pointer(PointerAction a, wb::Vec2 p, int button = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, button, 1, 1, {}});
        frame();
    }
    // What a screen reader has: the tree's node, not a description made for the test.
    const wb::AccessInfo& node(const wb::Widget& w, std::uint32_t part = 0) {
        const wb::AccessNode* n = ctx.accessibilityTree()->node({w.serial(), part});
        REQUIRE(n != nullptr);
        return n->info;
    }
    std::string value(const wb::Widget& w) { return node(w).value; }
};

// A number field with every signal it gives counted.
struct NumberFixture : Fixture {
    wb::NumberField& nf = col.add<wb::NumberField>(1.5);
    wb::Button& other = col.add<wb::Button>("other");
    int signals = 0;
    NumberFixture() {
        const auto count = [this](auto&&...) { ++signals; };
        nf.changed.connect(count);
        nf.submitted.connect(count);
        nf.editBegun.connect(count);
        nf.valueChanged.connect(count);
        nf.editEnded.connect(count);
        frame();
    }
};

struct GridFixture : Fixture {
    double size = 1.5;
    wb::PropertyVector place{{0.25, 2.5}, 2};
    wb::UndoStack undo;
    int sets = 0;
    wb::PropertyGrid& grid = col.add<wb::PropertyGrid>();

    GridFixture() {
        wb::PropertySet set;
        set.objects = 1;
        PropertyDesc a;
        a.id = "size";
        a.type = PropertyType::Float;
        a.get = [this](std::size_t) { return PropertyValue(size); };
        a.set = [this](std::size_t, const PropertyValue& v) {
            size = std::get<double>(v);
            ++sets;
        };
        set.properties.push_back(std::move(a));
        PropertyDesc b;
        b.id = "place";
        b.type = PropertyType::Vector;
        b.get = [this](std::size_t) { return PropertyValue(place); };
        b.set = [this](std::size_t, const PropertyValue& v) {
            place = std::get<wb::PropertyVector>(v);
            ++sets;
        };
        set.properties.push_back(std::move(b));
        grid.layout().preferred = wb::Size{800, 600};
        grid.setUndoStack(&undo);
        grid.setProperties(std::move(set));
        frame();
        frame();
    }
    wb::NumberField& field(const std::string& id, std::size_t i = 0) {
        wb::PropertyRow* r = grid.rowFor({id});
        REQUIRE(r != nullptr);
        return *all<wb::NumberField>(*r).at(i);
    }
};

std::string calendarTitle(Fixture& f, const wb::Calendar& c) { return f.node(c).description; }

}  // namespace

TEST_CASE("number fields show the region's decimal separator") {
    NumberFixture f;
    wb::NumberField& nf = f.nf;
    REQUIRE(nf.text() == "1.5");

    SUBCASE("live, and nothing else changes") {
        f.set(kComma);
        CHECK(nf.text() == "1,5");
        CHECK(f.value(nf) == "1,5");
        CHECK(nf.value() == 1.5);
        f.set(kArabic);
        CHECK(nf.text() == "1" + kArabicPoint + "5");
        f.set(Region{});
        CHECK(nf.text() == "1.5");
        CHECK(nf.value() == 1.5);
        CHECK(f.signals == 0);
        CHECK_FALSE(nf.editing());
    }
    SUBCASE("a field made later, and one hidden during the change") {
        nf.setVisible(false, wb::Transition::Immediate);
        f.set(kComma);
        CHECK(nf.text() == "1,5");
        auto& late = f.col.add<wb::NumberField>(-2.25);
        f.frame();
        CHECK(late.text() == "-2,25");
        CHECK(late.value() == -2.25);
        // Its setters show it at once.
        auto& set = f.col.add<wb::NumberField>();
        set.setValue(0.5);
        CHECK(set.text() == "0,5");
    }
    SUBCASE("every kind of number") {
        f.set(kArabic);
        const auto shown = [&](double v) { return nf.setValue(v).text(); };
        CHECK(shown(12) == "12");
        CHECK(shown(1234567.25) == "1234567" + kArabicPoint + "25");  // no group separator
        CHECK(shown(-0.5) == "-0" + kArabicPoint + "5");
        CHECK(shown(1.5e20) == "1" + kArabicPoint + "5e+20");
        nf.setInteger(true).setValue(7.4);
        CHECK(nf.text() == "7");
    }
    SUBCASE("typed numbers") {
        const auto typed = [&](const std::string& text) {
            nf.setValue(99);
            f.retype(nf, text);
            f.key(Key::Enter);
            return nf.value();
        };
        for (const Region& r : {Region{}, kComma, kArabic}) {
            CAPTURE(r.decimalSeparator);
            f.set(r);
            CHECK(typed("1,5") == 1.5);
            CHECK(typed("1.5") == 1.5);
            CHECK(nf.text() == "1" + r.decimalSeparator + "5");
            CHECK(typed("1,5*2") == 3);
            CHECK(typed("(0.5+,25)*2") == 1.5);
            CHECK(typed("1,5e1") == 15);
            // A group separator means what it always did.
            CHECK(typed("1.234") == 1.234);
            CHECK(typed("1.234,5") == 99);
        }
        CHECK(typed("2" + kArabicPoint + "5") == 2.5);
        CHECK(typed(kArabicPoint + "5*(1" + kArabicPoint + "5+0.5)") == 1);
        CHECK(typed("1" + kArabicPoint + "5e1") == 15);
        CHECK(typed("1" + kArabicPoint + "2" + kArabicPoint + "3") == 99);
        nf.setText("3" + kArabicPoint + "5");
        CHECK(nf.value() == 3.5);
        nf.setText("4.5");
        CHECK(nf.value() == 4.5);
        // Only while it is the region's.
        f.set(kComma);
        f.retype(nf, "2" + kArabicPoint + "5");
        CHECK(nf.text() == "25");
    }
    SUBCASE("the selection stays on its digits") {
        nf.setValue(12.75);
        nf.focus();
        nf.setSelection(1, 4);
        REQUIRE(nf.selectedText() == "2.7");
        f.set(kArabic);
        CHECK(nf.selectedText() == "2" + kArabicPoint + "7");
        CHECK(nf.caret() == 5);
        f.set(kComma);
        CHECK(nf.selectedText() == "2,7");
        nf.selectAll();
        f.set(kArabic);
        CHECK(nf.selectedText() == nf.text());
        CHECK(nf.hasFocus());
    }
    SUBCASE("steps") {
        nf.setStep(0.5);
        nf.focus();
        f.set(kComma);
        f.key(Key::Up);
        f.key(Key::Up);
        CHECK(nf.value() == 2.5);
        CHECK(nf.text() == "2,5");
    }
}

TEST_CASE("a scrub and an unfinished entry go on over a region change") {
    NumberFixture f;
    wb::NumberField& nf = f.nf;

    SUBCASE("a scrub") {
        nf.setDragSpeed(0.25);
        const wb::Vec2 at = nf.bounds().center();
        f.pointer(PointerAction::Down, at);
        f.pointer(PointerAction::Move, {at.x + 11, at.y});
        const double held = nf.value();
        REQUIRE(held == 4.25);
        f.signals = 0;
        f.set(kComma);
        CHECK(nf.value() == held);
        CHECK(nf.text() == "4,25");
        CHECK(nf.editing());
        CHECK(f.signals == 0);
        f.pointer(PointerAction::Move, {at.x + 12, at.y});
        CHECK(nf.value() == 4.5);
        f.key(Key::Escape);
        CHECK(nf.value() == 1.5);
        CHECK(nf.text() == "1,5");
        f.pointer(PointerAction::Up, {at.x + 12, at.y});
    }
    SUBCASE("typed text") {
        f.retype(nf, "2.");
        f.signals = 0;
        f.set(kComma);
        CHECK(nf.text() == "2.");
        CHECK(nf.caret() == 2);
        CHECK(nf.value() == 1.5);
        CHECK(f.signals == 0);
        f.type("5");
        f.key(Key::Enter);
        CHECK(nf.value() == 2.5);
        CHECK(nf.text() == "2,5");
        f.retype(nf, "9");
        f.set(Region{});
        CHECK(nf.text() == "9");
        f.key(Key::Escape);  // back to the value, as it is written now
        CHECK(nf.text() == "2.5");
        CHECK(nf.value() == 2.5);
    }
    SUBCASE("an entry with its own separator") {
        const auto arabic = [&](const std::string& text) {
            nf.setValue(1.5);
            f.set(kArabic);
            f.retype(nf, text);
            f.set(kComma);
        };
        arabic("2" + kArabicPoint + "5");
        CHECK(nf.text() == "2" + kArabicPoint + "5");
        f.key(Key::Enter);
        CHECK(nf.value() == 2.5);
        CHECK(nf.text() == "2,5");
        // Edited further, over a second change, and with a value set before that is heard.
        arabic("(1" + kArabicPoint + "5");
        f.type("+0,5)*2");
        f.ctx.setRegion({.decimalSeparator = "'"});
        nf.setValue(7);
        f.frame();
        f.key(Key::Enter);
        CHECK(nf.value() == 4);
        CHECK(nf.text() == "4");
        // With the next entry it is over.
        f.retype(nf, "2" + kArabicPoint + "5");
        CHECK(nf.text() == "25");
    }
    SUBCASE("a number typed over an old entry has the new separator only") {
        const std::string old = "2" + kArabicPoint + "5";
        f.set(kArabic);
        f.retype(nf, old);
        f.set(kComma);
        nf.selectAll();
        SUBCASE("typed") { f.type(old); }
        SUBCASE("pasted") {
            f.platform.clipboard = old + " ";
            f.shortcut(Key::V);
        }
        CHECK(nf.text().starts_with("25"));
        // Undo brings the old entry back, and it reads as it did; redo the new one.
        const std::string anew = nf.text();
        f.shortcut(Key::Z);
        CHECK(nf.text() == old);
        f.shortcut(Key::Z, true);
        CHECK(nf.text() == anew);
        f.shortcut(Key::Z);
        f.key(Key::Enter);
        CHECK(nf.value() == 2.5);
        CHECK(nf.text() == "2,5");
    }
    SUBCASE("a number a screen reader sets over an old entry has the new separator only") {
        f.set(kArabic);
        f.retype(nf, "2" + kArabicPoint + "5");
        f.set(kComma);
        f.setText(nf, "3" + kArabicPoint + "5");  // committed at once
        CHECK(nf.text() == "35");
        CHECK(nf.value() == 35);
    }
    SUBCASE("undo to an entry deleted before the change") {
        f.set(kArabic);
        f.retype(nf, "2" + kArabicPoint + "5");
        nf.selectAll();
        f.key(Key::Backspace);
        f.set(kComma);
        f.shortcut(Key::Z);
        CHECK(nf.text() == "2" + kArabicPoint + "5");
        f.key(Key::Enter);
        CHECK(nf.value() == 2.5);
    }
    SUBCASE("undo to the number shown before is no entry") {
        nf.setDecimals(1);
        nf.setValue(1.26);
        f.set(kArabic);
        nf.focus();
        nf.selectAll();
        f.type("7");
        f.set(kComma);
        f.signals = 0;
        f.shortcut(Key::Z);
        CHECK(nf.text() == "1,3");
        f.key(Key::Enter);
        CHECK(nf.value() == 1.26);
    }
    SUBCASE("an empty entry and a mixed field") {
        f.retype(nf, "");
        f.set(kComma);
        CHECK(nf.text().empty());
        f.key(Key::Escape);
        CHECK(nf.text() == "1,5");
        nf.setMixed(true);
        f.set(kArabic);
        CHECK(nf.text().empty());
        CHECK(nf.mixed());
        CHECK(nf.placeholder() == "\u2014");
    }
    SUBCASE("text being composed") {
        nf.focus();
        f.compose("12");
        f.signals = 0;
        f.set(kComma);
        CHECK(nf.text() == "1.5");  // untouched: another text would end the composition
        f.compose("");              // given up
        CHECK(nf.hasFocus());
        CHECK(nf.text() == "1,5");
        f.compose("4");
        f.set(kArabic);
        CHECK(nf.text() == "1,5");
        f.other.focus();
        f.frame();
        CHECK(nf.text() == "1" + kArabicPoint + "5");
        CHECK(nf.value() == 1.5);
        CHECK(f.signals == 0);
        nf.focus();
        nf.selectAll();
        f.compose("3");
        f.set(Region{});
        f.type("3");  // the input method's result
        f.key(Key::Enter);
        CHECK(nf.value() == 3);
    }
}

TEST_CASE("a number field's placeholder is the app's only where the app set it") {
    using Own = wb::detail::OwnText;
    NumberFixture f;
    f.nf.setMixed(true);
    CHECK(f.nf.placeholder() == "\u2014");
    CHECK_FALSE(Own::isAppSet(f.nf, Own::Placeholder));
    f.nf.setMixed(false);
    CHECK(f.nf.placeholder().empty());
    CHECK_FALSE(Own::isAppSet(f.nf, Own::Placeholder));
    f.nf.setPlaceholder("\u2014");
    f.nf.setMixed(true);
    f.nf.setValue(2);
    CHECK(f.nf.placeholder() == "\u2014");
    CHECK(Own::isAppSet(f.nf, Own::Placeholder));
    // Given through the base class: the dash still shows while mixed.
    static_cast<wb::TextField&>(f.nf).setPlaceholder("size");
    f.nf.setMixed(true);
    CHECK(f.nf.placeholder() == "\u2014");
}

TEST_CASE("saved numbers keep the point") {
    GridFixture f;
    const auto text = [&](const std::string& id) {
        const wb::PropertyRow* r = f.grid.rowFor({id});
        REQUIRE(r != nullptr);
        const PropertyDesc& d = f.grid.properties().properties[id == "size" ? 0 : 1];
        return wb::propertyValueToText(d, d.get(0));
    };
    PropertyDesc colour;
    colour.type = PropertyType::Color;
    colour.meta.hdr = true;
    auto& dock = f.col.add<wb::DockSpace>();
    dock.layout().preferred = wb::Size{800, 200};
    dock.addPanel("a", "A");
    dock.addPanel("b", "B", {"a", wb::DockSide::Right, 0.25f});
    f.frame();
    const std::string layout = dock.saveLayout();
    REQUIRE(layout.find("0.2500") != std::string::npos);
    for (const Region& r : {Region{}, kComma, kArabic}) {
        CAPTURE(r.decimalSeparator);
        f.set(r);
        CHECK(text("size") == "1.5");
        CHECK(text("place") == "(0.25, 2.5)");
        CHECK(wb::propertyValueToText(colour, PropertyValue(wb::ColorF{1.5f, 0.25f, 0, 1})) ==
              "(1.5000, 0.2500, 0.0000, 1.0000)");
        CHECK(dock.saveLayout() == layout);
        CHECK(dock.restoreLayout(layout));
        const wb::ThemeParseResult theme = wb::parseTheme("Button { radius: 1.5 }");
        REQUIRE(theme.ok());
        CHECK(theme.theme->resolve("Button", "", {}).radius == 1.5f);
        CHECK(f.field("size").text() == "1" + r.decimalSeparator + "5");
        CHECK(f.field("place", 0).text() == "0" + r.decimalSeparator + "25");
        CHECK(f.field("place", 1).text() == "2" + r.decimalSeparator + "5");
        const wb::Rect b = f.grid.rowFor({"size"})->nameLabel()->bounds();
        f.platform.clipboard.clear();
        f.pointer(PointerAction::Down, {b.x + 2, b.y + b.h * 0.5f}, 2);
        f.pointer(PointerAction::Up, {b.x + 2, b.y + b.h * 0.5f}, 2);
        f.key(Key::Down);
        f.key(Key::Enter);  // "Copy", the menu's first item
        CHECK(f.platform.clipboard == "1.5");
    }
    CHECK(f.sets == 0);
    CHECK(f.undo.count() == 0);
}

TEST_CASE("a region change leaves a property grid's edits alone") {
    GridFixture f;
    wb::NumberField& nf = f.field("size");

    SUBCASE("a scrub is one undo step") {
        const wb::Rect l = f.grid.rowFor({"size"})->nameLabel()->bounds();
        const wb::Vec2 at{l.x + 4, l.y + l.h * 0.5f};
        f.pointer(PointerAction::Down, at);
        f.pointer(PointerAction::Move, {at.x + 20, at.y});
        const double held = f.size;
        REQUIRE(held > 1.5);
        const int before = f.sets;
        f.set(kComma);
        CHECK(f.size == held);
        CHECK(f.sets == before);
        CHECK(f.grid.editing());
        f.pointer(PointerAction::Move, {at.x + 40, at.y});
        CHECK(f.size > held);
        f.pointer(PointerAction::Up, {at.x + 40, at.y});
        CHECK(f.undo.count() == 1);
        f.undo.undo();
        CHECK(f.size == 1.5);
        f.frame();
        f.grid.refresh();
        CHECK(nf.text() == "1,5");
    }
    SUBCASE("typed text under a filter keeps its row") {
        f.grid.setFilterText("size");
        f.frame();
        wb::NumberField& typed = f.field("size");
        f.retype(typed, "7");
        f.set(kComma);
        REQUIRE(f.grid.rowFor({"size"}) != nullptr);
        CHECK(&f.field("size") == &typed);
        CHECK(typed.text() == "7");
        CHECK(typed.hasFocus());
        CHECK(f.sets == 0);
        f.key(Key::Enter);
        CHECK(f.size == 7);
        CHECK(f.undo.count() == 1);
    }
}

TEST_CASE("a colour picker's fields and spoken values follow the region") {
    Fixture f;
    auto& picker = f.col.add<wb::ColorPicker>();
    picker.setHdr(true);
    picker.setColor({1.5f, 0.25f, 0.5f, 0.255f});
    picker.setSwatches({{1, 0, 0, 1}});
    f.frame();
    const std::vector<wb::NumberField*> fields = all<wb::NumberField>(picker);
    REQUIRE(fields.size() == 5);
    REQUIRE(fields[3]->text() == "25.5");
    REQUIRE(fields[4]->text() == "0.58");
    const wb::ColorF before = picker.color();
    std::vector<wb::ColorF> seen;
    picker.onColorChanged([&](wb::ColorF c) { seen.push_back(c); });
    f.set(kArabic);
    CHECK(picker.color() == before);
    CHECK(seen.empty());
    CHECK(fields[3]->text() == "25" + kArabicPoint + "5");
    CHECK(f.value(*fields[4]) == "0" + kArabicPoint + "58");
    // A swatch commits typed text first: a field that shows its value has none.
    wb::Button* swatch = nullptr;
    for (wb::Button* b : all<wb::Button>(picker))
        if (b->label() == "Swatch") swatch = b;
    REQUIRE(swatch != nullptr);
    swatch->clicked.emit();
    f.frame();
    CHECK(seen == std::vector<wb::ColorF>{{1, 0, 0, 1}});
    CHECK(fields[3]->text() == "100");
    seen.clear();
    fields[4]->TextField::setText("1" + kArabicPoint + "5");
    swatch->clicked.emit();
    f.frame();
    REQUIRE(seen.size() == 2);
    CHECK(seen[0].r == doctest::Approx(std::exp2(1.5)));
    CHECK(fields[4]->text() == "0");
}

TEST_CASE("a slider speaks its value as the region writes it") {
    Fixture f;
    auto& slider = f.col.add<wb::Slider>(0.f, 1.f, 0.25f);
    auto& bar = f.col.add<wb::ProgressBar>();
    bar.setValue(0.5f);
    f.frame();
    CHECK(f.value(slider) == "0.25");
    f.set(kArabic);
    CHECK(f.value(slider) == "0" + kArabicPoint + "25");
    CHECK(f.value(bar) == "50%");
    CHECK(f.node(slider).range->now == 0.25);
}

TEST_CASE("numbers in dialogs and sizes follow the region") {
    Fixture f;

    SUBCASE("askNumber accepts its own shown text") {
        for (const Region& r : {kComma, kArabic}) {
            CAPTURE(r.decimalSeparator);
            f.set(r);
            std::optional<double> answer;
            wb::Dialog& d = wb::askNumber(f.win, "T", "L", 99.99996, 0.5, 99.99996,
                                          [&](std::optional<double> v) { answer = v; });
            f.frame();
            CHECK(all<wb::NumberField>(d).at(0)->text() == "100");  // rounded past the maximum
            CHECK(all<wb::NumberField>(d).at(0)->invalidReason().empty());
            f.key(Key::Enter);
            f.frame();
            CHECK(answer == 99.99996);
            wb::Dialog& e = wb::askNumber(f.win, "T", "L", 0.12345, 0, 1, [&](std::optional<double> v) { answer = v; });
            f.frame();
            CHECK(all<wb::NumberField>(e).at(0)->text() == "0" + r.decimalSeparator + "123");
            f.key(Key::Enter);
            f.frame();
            CHECK(answer == 0.12345);  // the shown text is no entry: not 0.123
        }
    }
    SUBCASE("its messages") {
        wb::Dialog& d = wb::askNumber(f.win, "T", "L", 1.5, 0.5, 2.5, {});
        f.frame();
        wb::NumberField& nf = *all<wb::NumberField>(d).at(0);
        f.type("9");
        CHECK(nf.invalidReason() == "Enter a number from 0.5 to 2.5");
        f.set(kComma);
        CHECK(nf.text() == "9");
        CHECK(nf.invalidReason() == "Enter a number from 0,5 to 2,5");
        const auto error = [&] {
            for (const wb::Label* l : all<wb::Label>(d))
                if (l->tag() == "dialog-error") return l->text();
            return std::string("no label");
        };
        CHECK(error() == "Enter a number from 0,5 to 2,5");
        nf.selectAll();
        f.type("2,25");
        CHECK(error().empty());
        // Text that only the last region reads was right when it was typed, and stays so.
        f.set(kArabic);
        nf.selectAll();
        f.type("2" + kArabicPoint + "25");
        CHECK(error().empty());
        std::optional<double> answer;
        d.finished.connect([&](int) { answer = nf.value(); });
        f.set(kComma);
        CHECK(error().empty());
        CHECK(nf.text() == "2" + kArabicPoint + "25");
        nf.selectAll();
        f.key(Key::Right);
        f.key(Key::Backspace);
        f.key(Key::Backspace);
        f.type("6");
        CHECK(error() == "Enter a number from 0,5 to 2,5");
        f.key(Key::Backspace);
        f.type("2");
        f.key(Key::Enter);
        CHECK(answer == 2.2);
    }
    SUBCASE("askNumber reads text typed over an old entry with the new separator only") {
        wb::Dialog& d = wb::askNumber(f.win, "T", "L", 1.5, 0, 99, {});
        f.frame();
        wb::NumberField& nf = *all<wb::NumberField>(d).front();
        std::optional<double> answer;
        d.finished.connect([&](int) { answer = nf.value(); });
        f.set(kArabic);
        const std::string old = "2" + kArabicPoint + "5";
        f.retype(nf, old);
        f.set(kComma);
        nf.selectAll();
        f.type(old);
        CHECK(nf.text() == "25");
        SUBCASE("kept") {
            f.key(Key::Enter);
            CHECK(answer == 25);
        }
        SUBCASE("undone") {
            f.shortcut(Key::Z);
            f.key(Key::Enter);
            CHECK(answer == 2.5);
        }
    }
    SUBCASE("an app's check sees the text shown, and its message stays") {
        Texts seen;
        wb::Dialog& d = wb::askNumber(f.win, "T", "L", 1.5, 0, 9, {}, {.validate = [&](std::string_view t) {
            seen.emplace_back(t);
            return std::optional<std::string>("No 1.5");
        }});
        f.frame();
        f.set(kComma);
        CHECK(seen.front() == "1.5");
        CHECK(seen.back() == "1,5");
        CHECK(all<wb::NumberField>(d).at(0)->invalidReason() == "No 1.5");
    }
    SUBCASE("file sizes, in the rows in view") {
        std::set<std::string> shaped;
        f.ctx.setFontProvider(std::make_unique<SpyFont>(&shaped));
        auto fs = std::make_shared<wb::MemoryFileSystem>();
        fs->addFile("/home/b.png", 1536).addFile("/home/a.txt", 12);
        wb::FileDialog* d = wb::openFileDialog(f.win, fs, {.startDirectory = "/home"}, [](const wb::FileDialogResult&) {});
        REQUIRE(d != nullptr);
        f.frame();
        const auto drawn = [&] {
            shaped.clear();
            f.frame();
            f.ctx.paintWindow(f.win);
        };
        drawn();
        const wb::ListModel* model = d->table().model();
        const auto size = [&](std::string_view name) {
            for (std::size_t i = 0; i < model->rowCount(); ++i)
                if (model->text(i, 0) == name) return model->text(i, 1);
            return std::string("no such row");
        };
        CHECK(size("b.png") == "1.5 KB");
        shaped.clear();
        f.ctx.setRegion(kComma);
        f.frame();
        f.ctx.paintWindow(f.win);
        CHECK(size("b.png") == "1,5 KB");
        CHECK(size("a.txt") == "12 B");
        CHECK(shaped.contains("1,5 KB"));
        f.set(kArabic);
        CHECK(shaped.contains("1" + kArabicPoint + "5 KB"));
        // A dialog opened in the region.
        f.set(kComma);
        wb::FileDialog* later =
            wb::openFileDialog(f.win, fs, {.startDirectory = "/home"}, [](const wb::FileDialogResult&) {});
        REQUIRE(later != nullptr);
        f.frame();
        model = later->table().model();
        CHECK(size("b.png") == "1,5 KB");
    }
}

TEST_CASE("a file dialog writes the date of a file as the region does") {
    struct Files : wb::MemoryFileSystem {
        std::string formatTime(std::int64_t t) const override {
            switch (t) {
            case 1: return "yesterday 10:00";
            case 2: return "2023-11-14 22:13:20";
            case 3: return "2023-13-14 22:13";
            case 4: return "2023-11-14 25:13";
            case 5: return "2023-11-14T22:13";
            default: return MemoryFileSystem::formatTime(t);
            }
        }
    };
    Fixture f;
    std::set<std::string> shaped;
    f.ctx.setFontProvider(std::make_unique<SpyFont>(&shaped));
    auto fs = std::make_shared<Files>();
    fs->addFile("/home/new.txt", 1, 1700000000).addFile("/home/old.txt", 1, 1675000000);  // 2023-01-29
    for (int i = 1; i <= 5; ++i) fs->addFile("/home/own" + std::to_string(i), 1, i);
    fs->addFile("/home/none", 1);
    wb::FileDialog* d = wb::openFileDialog(f.win, fs, {.startDirectory = "/home"}, [](const wb::FileDialogResult&) {});
    REQUIRE(d != nullptr);
    f.frame();
    const auto time = [&](std::string_view name) {
        const wb::ListModel& m = *d->table().model();
        for (std::size_t i = 0; i < m.rowCount(); ++i)
            if (m.text(i, 0) == name) return m.text(i, 2);
        return std::string("no such row");
    };
    CHECK(time("new.txt") == "2023-11-14 22:13");
    shaped.clear();
    f.set({.dateFormat = "DD/MM/YYYY"});
    f.ctx.paintWindow(f.win);
    CHECK(time("new.txt") == "14/11/2023 22:13");
    CHECK(shaped.contains("14/11/2023 22:13"));
    // An app's own text is shown as it is.
    CHECK(time("own1") == "yesterday 10:00");
    CHECK(time("own2") == "2023-11-14 22:13:20");
    CHECK(time("own3") == "2023-13-14 22:13");
    CHECK(time("own4") == "2023-11-14 25:13");
    CHECK(time("own5") == "2023-11-14T22:13");
    CHECK(time("none").empty());
    // Sorted by time, not by the text: "29/01/2023" is the older.
    d->table().setSort(2, wb::SortOrder::Descending);
    REQUIRE(d->entries().size() == 8);
    CHECK(d->entries()[0].name == "new.txt");
    CHECK(d->entries()[1].name == "old.txt");
    d->table().setSort(2, wb::SortOrder::Ascending);
    CHECK(d->entries()[7].name == "new.txt");
    f.set(Region{});
    CHECK(time("new.txt") == "2023-11-14 22:13");
}

TEST_CASE("a counter follows the region until told otherwise") {
    Fixture f;
    auto& c = f.col.add<wb::Counter>();
    c.setDecimals(2).setNumberImmediate(1234567.5);
    f.frame();
    REQUIRE(c.displayedText() == "1234567.50");

    SUBCASE("live, with groups only where it groups") {
        const float width = c.measure({900, 900}).w;
        f.set(kArabic);
        CHECK(c.displayedText() == "1234567" + kArabicPoint + "50");
        CHECK(f.value(c) == "1234567" + kArabicPoint + "50");
        c.setGrouping(true);
        CHECK(c.displayedText() == "1\u066c234\u066c567" + kArabicPoint + "50");
        f.set(kGerman);
        CHECK(c.displayedText() == "1.234.567,50");
        CHECK(c.bounds().w > width);
        CHECK(c.number() == 1234567.5);
        f.set(Region{});
        CHECK(c.displayedText() == "1,234,567.50");
    }
    SUBCASE("one made later, and a time") {
        f.set(kComma);
        auto& late = f.col.add<wb::Counter>();
        late.setTimeFormat(wb::CounterTime::MinSecMillis).setNumberImmediate(61.5);
        f.frame();
        CHECK(late.displayedText() == "1:01,500");
    }
    SUBCASE("its own separators win, each by itself") {
        c.setGrouping(true).setDecimalSeparator(".");  // the default, but the app's
        f.set(kGerman);
        CHECK(c.displayedText() == "1,234,567.50");  // never one mark for both
        c.setGroupSeparator(" ");
        f.set(kArabic);
        CHECK(c.displayedText() == "1 234 567.50");
        // Set after the region.
        auto& after = f.col.add<wb::Counter>();
        after.setDecimals(1).setGrouping(true).setNumberImmediate(1000.5);
        f.frame();
        after.setDecimalSeparator("d");
        f.set(kGerman);
        CHECK(after.displayedText() == "1.000d5");
        after.setGroupSeparator("");
        f.set(kArabic);
        CHECK(after.displayedText() == "1000d5");
    }
    SUBCASE("its own separator is not used twice") {
        c.setGrouping(true).setGroupSeparator(".");
        CHECK(c.displayedText() == "1.234.567,50");
        c.setGrouping(false);  // no groups, no clash
        CHECK(c.displayedText() == "1234567.50");
        c.setGrouping(true);
        f.set({.decimalSeparator = "'"});
        CHECK(c.displayedText() == "1.234.567'50");
        f.set(Region{});
        CHECK(c.displayedText() == "1.234.567,50");
        c.setDecimalSeparator(".");  // both the app's: as it says
        CHECK(c.displayedText() == "1.234.567.50");
        auto& time = f.col.add<wb::Counter>();
        time.setGrouping(true).setGroupSeparator(".").setTimeFormat(wb::CounterTime::MinSecMillis);
        time.setNumberImmediate(61.5);
        f.frame();
        CHECK(time.displayedText() == "1:01.500");
        time.setTimeFormat(wb::CounterTime::Off).setDecimals(1);
        CHECK(time.displayedText() == "61,5");
    }
    SUBCASE("a count goes on") {
        c.setDecimals(1).setNumberImmediate(0);
        c.setNumber(10);
        f.ctx.update(0.1);
        const double shown = c.number();
        const std::string before(c.displayedText());
        REQUIRE(before != "10.0");
        f.set(kComma);
        std::string now(c.displayedText());
        REQUIRE(now.find(',') != std::string::npos);
        now[now.find(',')] = '.';
        CHECK(now == before);
        CHECK(c.number() == shown);
        for (int i = 0; i < 20; ++i) f.ctx.update(0.1);
        CHECK(c.displayedText() == "10,0");
    }
}

TEST_CASE("dates follow the region") {
    Fixture f;
    constexpr Date kDay{2026, 12, 22};  // a Tuesday

    SUBCASE("the first weekday") {
        std::set<std::string> shaped;
        auto& cal = f.col.add<wb::Calendar>(kDay);
        auto& own = f.col.add<wb::Calendar>(kDay);
        own.setFirstWeekday(0);  // the default, but the app's
        auto& late = f.col.add<wb::Calendar>(kDay);
        f.frame();
        const auto first = [&](const wb::Calendar& c) { return c.cellDate(0); };
        REQUIRE(first(cal) == Date{2026, 11, 30});
        f.set({.firstWeekday = 6});
        CHECK(cal.firstWeekday() == 6);
        CHECK(first(cal) == Date{2026, 11, 29});
        CHECK(f.node(cal, 1).name == "Sunday 29 November 2026");
        CHECK(cal.date() == kDay);
        CHECK(own.firstWeekday() == 0);
        CHECK(first(own) == Date{2026, 11, 30});
        late.setFirstWeekday(3);
        CHECK(late.firstWeekday() == 3);
        late.setFirstWeekday(0);
        f.set({.firstWeekday = 5});
        CHECK(late.firstWeekday() == 0);
        CHECK(cal.firstWeekday() == 5);
        late.setFirstWeekday(9);  // ignored: not even the app's
        cal.setFirstWeekday(-1);
        f.set({.firstWeekday = 4});
        CHECK(cal.firstWeekday() == 4);
        cal.focus();
        f.key(Key::Home);  // the start of the week: Friday
        CHECK(cal.date() == Date{2026, 12, 18});
    }
    SUBCASE("a date field's calendar, not yet opened and open") {
        auto& df = f.col.add<wb::DateField>(kDay);
        f.frame();
        f.set({.firstWeekday = 6});
        REQUIRE(df.calendar() == nullptr);
        df.open();
        f.frame();
        REQUIRE(df.isOpen());
        CHECK(df.calendar()->cellDate(0) == Date{2026, 11, 29});
        f.set({.firstWeekday = 0});
        CHECK(df.isOpen());
        CHECK(df.calendar()->cellDate(0) == Date{2026, 11, 30});
    }
    SUBCASE("the date format") {
        auto& df = f.col.add<wb::DateField>(kDay);
        auto& own = f.col.add<wb::DateField>(kDay);
        own.setFormat("YYYY-MM-DD");  // the default, but the app's
        auto& empty = f.col.add<wb::DateField>();
        int signals = 0;
        df.onDateChanged([&](std::optional<Date>) { ++signals; });
        f.frame();
        REQUIRE(df.textField().text() == "2026-12-22");
        f.set(kGerman);
        CHECK(df.format() == "DD.MM.YYYY");
        CHECK(df.textField().text() == "22.12.2026");
        CHECK(f.value(df.textField()) == "22.12.2026");
        CHECK(df.date() == kDay);
        CHECK(own.textField().text() == "2026-12-22");
        CHECK(empty.textField().text().empty());
        CHECK_FALSE(empty.date().has_value());
        CHECK(signals == 0);

        auto& late = f.col.add<wb::DateField>(kDay);
        f.frame();
        CHECK(late.textField().text() == "22.12.2026");
        late.setFormat("D/M/YYYY");
        f.set({.dateFormat = "YYYY/MM/DD"});
        CHECK(late.textField().text() == "22/12/2026");
        CHECK(df.textField().text() == "2026/12/22");
        f.retype(df.textField(), "2027/01/02");  // the new format's characters can be typed, and read
        f.key(Key::Enter);
        CHECK(df.date() == Date{2027, 1, 2});
        CHECK(signals == 1);
    }
    SUBCASE("an unfinished entry stays") {
        auto& df = f.col.add<wb::DateField>(kDay);
        f.frame();
        f.retype(df.textField(), "2027-0");
        f.set(kGerman);
        CHECK(df.textField().text() == "2027-0");
        CHECK(df.textField().hasFocus());
        CHECK(df.date() == kDay);
        CHECK(df.invalidReason().empty());
        CHECK(df.format() == "YYYY-MM-DD");
        f.type("3-05");  // the characters it was typed with still pass, and it is read as it was typed
        CHECK(df.textField().text() == "2027-03-05");
        f.key(Key::Enter);
        CHECK(df.date() == Date{2027, 3, 5});
        // Shown again, it is no entry any more.
        CHECK(df.textField().text() == "05.03.2027");
        CHECK(df.format() == "DD.MM.YYYY");
        f.set(Region{});
        CHECK(df.textField().text() == "2027-03-05");
    }
    SUBCASE("an entry is read in the format it was typed in") {
        const Region dayFirst{.dateFormat = "DD/MM/YYYY"}, monthFirst{.dateFormat = "MM/DD/YYYY"};
        constexpr Date kMarch{2027, 3, 5};
        auto& df = f.col.add<wb::DateField>(kDay);
        auto& other = f.col.add<wb::Button>("other");
        f.set(dayFirst);
        wb::TextField& text = df.textField();
        const auto change = [&] {
            f.retype(text, "05/03/2027");
            f.ctx.setRegion(monthFirst);
        };
        SUBCASE("Enter") {
            change();
            f.frame();
            CHECK(text.text() == "05/03/2027");
            f.key(Key::Enter);
            CHECK(df.date() == kMarch);
            CHECK(text.text() == "03/05/2027");
        }
        SUBCASE("focus leaves in the frame of the change") {
            change();
            other.focus();
            f.frame();
            CHECK(df.date() == kMarch);
            CHECK(text.text() == "03/05/2027");
        }
        SUBCASE("Escape is not the field's, and the entry goes on") {
            change();
            f.frame();
            f.key(Key::Escape);
            CHECK(text.text() == "05/03/2027");
            CHECK(df.format() == "DD/MM/YYYY");
            df.setDate(df.date());  // the app drops it
            CHECK(text.text() == "12/22/2026");
            CHECK(df.format() == "MM/DD/YYYY");
        }
        SUBCASE("edited further") {
            change();
            f.frame();
            f.key(Key::Backspace);
            f.type("8");
            f.key(Key::Enter);
            CHECK(df.date() == Date{2028, 3, 5});
            CHECK(text.text() == "03/05/2028");
        }
        SUBCASE("deleted, a new one is read in the new format") {
            SUBCASE("in an empty field") { df.setDate(std::nullopt); }
            SUBCASE("in one with a date") {}
            change();
            f.frame();
            CHECK(df.format() == "DD/MM/YYYY");
            text.selectAll();
            f.key(Key::Backspace);
            CHECK(df.format() == "MM/DD/YYYY");
            f.type("03/05/2027");
            f.key(Key::Enter);
            CHECK(df.date() == kMarch);
        }
        SUBCASE("refused, then put right") {
            change();
            f.frame();
            f.key(Key::Backspace);
            f.key(Key::Enter);
            CHECK(df.invalidReason() == "Not a date (expected 31/12/" + std::to_string(Date::today().year) + ")");
            f.type("7");
            f.key(Key::Enter);
            CHECK(df.date() == kMarch);
            CHECK(df.invalidReason().empty());
        }
    }
    SUBCASE("text being composed") {
        auto& df = f.col.add<wb::DateField>(kDay);
        auto& other = f.col.add<wb::Button>("other");
        f.frame();
        df.textField().focus();
        f.compose("1");
        f.set(kGerman);
        CHECK(df.textField().text() == "2026-12-22");
        f.compose("");
        other.focus();
        f.frame();
        CHECK(df.textField().text() == "22.12.2026");
        CHECK(df.date() == kDay);
        CHECK(df.invalidReason().empty());
    }
    SUBCASE("a composition's end lets the format follow") {
        auto& df = f.col.add<wb::DateField>();
        f.frame();
        df.textField().focus();
        f.compose("0");
        f.set(kGerman);
        CHECK(df.format() == "YYYY-MM-DD");
        f.compose("");  // given up: nothing was typed
        CHECK(df.format() == "DD.MM.YYYY");
        f.compose("2");
        f.set(Region{});
        f.type("0");  // the input method's result: an entry in the format it was begun in
        CHECK(df.format() == "DD.MM.YYYY");
        CHECK(df.textField().text() == "0");
        f.type("5.03.2027");
        f.key(Key::Enter);
        CHECK(df.date() == Date{2027, 3, 5});
        CHECK(df.textField().text() == "2027-03-05");
    }
    SUBCASE("a commit before the change is heard") {
        auto& df = f.col.add<wb::DateField>(kDay);
        f.frame();
        f.retype(df.textField(), "2027-03-05");
        f.ctx.setRegion(kGerman);
        f.key(Key::Enter);  // read as it was typed, shown as it is written now
        CHECK(df.date() == Date{2027, 3, 5});
        CHECK(df.textField().text() == "05.03.2027");
        CHECK(df.format() == "DD.MM.YYYY");
    }
    SUBCASE("a selected date stays selected") {
        auto& df = f.col.add<wb::DateField>(kDay);
        f.frame();
        df.textField().focus();
        df.textField().selectAll();
        f.set(kGerman);
        CHECK(df.textField().selectedText() == "22.12.2026");
    }
}

TEST_CASE("a date typed over an old entry is read in the new format") {
    const Region dayFirst{.dateFormat = "DD/MM/YYYY"}, monthFirst{.dateFormat = "MM/DD/YYYY"};
    constexpr Date kDay{2026, 12, 22}, kMarch{2027, 3, 5}, kMay{2027, 5, 3};
    const std::string typed = "03/05/2027";
    Fixture f;
    auto& df = f.col.add<wb::DateField>(kDay);
    auto& other = f.col.add<wb::Button>("other");
    f.set(dayFirst);
    wb::TextField& text = df.textField();
    const auto entry = [&](const std::string& t, const Region& next) {
        f.retype(text, t);
        f.set(next);
        text.selectAll();
    };
    const auto isMarch = [&] {
        CHECK(text.text() == typed);
        CHECK(df.format() == "MM/DD/YYYY");
        f.key(Key::Enter);
        CHECK(df.date() == kMarch);
        CHECK(text.text() == typed);
    };
    SUBCASE("typed") {
        entry("05/", monthFirst);
        for (const char c : typed) f.type(std::string(1, c));
        isMarch();
    }
    SUBCASE("typed after the entry was refused and left") {
        entry("05/", monthFirst);
        other.focus();
        f.frame();
        const std::string year = std::to_string(Date::today().year);
        CHECK(df.invalidReason() == "Not a date (expected 31/12/" + year + ")");
        text.focus();
        text.selectAll();
        f.type("03/");
        CHECK(df.invalidReason() == "Not a date (expected 12/31/" + year + ")");
        f.type("05/2027");
        isMarch();
    }
    SUBCASE("pasted by key") {
        entry("05/", monthFirst);
        f.platform.clipboard = typed;
        f.shortcut(Key::V);
        isMarch();
    }
    SUBCASE("pasted over the same text") {
        entry(typed, monthFirst);
        f.platform.clipboard = typed;
        f.shortcut(Key::V);
        isMarch();
    }
    SUBCASE("pasted from the edit bar") {
        entry("05/", monthFirst);
        f.pasteFromBar(text, typed);
        isMarch();
    }
    SUBCASE("set by a screen reader") {
        SUBCASE("other text") { entry("05/", monthFirst); }
        SUBCASE("the same text") { entry(typed, monthFirst); }
        f.setText(text, typed);
        isMarch();
    }
    SUBCASE("set by the app") {
        entry("05/", monthFirst);
        text.setText(typed);
        isMarch();
    }
    SUBCASE("from an input method") {
        entry("05/", monthFirst);
        f.compose("03");
        SUBCASE("in one event") { f.type(typed); }
        SUBCASE("after the composition's end") {
            f.compose("");
            f.type(typed);
        }
        isMarch();
    }
    SUBCASE("a composition begun before the change is the old entry") {
        SUBCASE("over a selection") {
            f.retype(text, "05/");
            text.selectAll();
        }
        SUBCASE("in an empty field") { f.retype(text, ""); }
        f.compose("03");
        f.set(monthFirst);
        f.type(typed);
        CHECK(df.format() == "DD/MM/YYYY");
        f.key(Key::Enter);
        CHECK(df.date() == kMay);
        CHECK(text.text() == "05/03/2027");
    }
    SUBCASE("deleted and typed before a frame") {
        entry("05/", monthFirst);
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Backspace, true, false, {}});
        f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{typed});
        f.frame();
        isMarch();
    }
    SUBCASE("dropped on the emptied field") {
        entry("05/", monthFirst);
        const wb::Vec2 at = text.bounds().center();
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Backspace, true, false, {}});
        for (const auto a : {wb::OsDropAction::Begin, wb::OsDropAction::Move})
            f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{a, at, {}});
        f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Text, at, typed});
        f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Complete, at, {}});
        f.frame();
        isMarch();
    }
    SUBCASE("the new format's characters pass") {
        entry("05/", {.dateFormat = "YYYY-MM-DD"});
        SUBCASE("typed") { f.type("2027-03-05"); }
        SUBCASE("set") { f.setText(text, "2027-03-05"); }
        CHECK(text.text() == "2027-03-05");
        f.key(Key::Enter);
        CHECK(df.date() == kMarch);
    }
    SUBCASE("a refused text leaves the entry and its format") {
        entry("05/03/2027", {.dateFormat = "YYYY-MM-DD"});
        SUBCASE("typed") { f.type("/"); }
        SUBCASE("set") { f.setText(text, "/"); }
        CHECK(text.text() == "05/03/2027");
        CHECK(df.format() == "DD/MM/YYYY");
        f.key(Key::Enter);
        CHECK(df.date() == kMarch);
    }
    SUBCASE("an app's check that throws leaves the entry and its format") {
        entry("05/03/2027", monthFirst);
        const auto fails = [](auto&&) -> bool { throw std::runtime_error("check"); };
        SUBCASE("typed, the validator") {
            text.setValidator(fails);
            CHECK_THROWS_WITH(f.type(typed), "check");
        }
        SUBCASE("typed, the filter") {
            text.setInputFilter(fails);
            CHECK_THROWS_WITH(f.type(typed), "check");
        }
        SUBCASE("set by a screen reader") {
            text.setValidator(fails);
            CHECK_THROWS_WITH(f.setText(text, typed), "check");
        }
        CHECK(df.format() == "DD/MM/YYYY");
        text.setValidator({});
        text.setInputFilter({});
        CHECK(text.text() == "05/03/2027");
        f.key(Key::Enter);
        CHECK(df.date() == kMarch);
    }
    SUBCASE("a drop that an app's check throws on leaves the format") {
        entry("05/", monthFirst);
        const wb::Vec2 at = text.bounds().center();
        text.setValidator([](std::string_view) -> bool { throw std::runtime_error("check"); });
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Backspace, true, false, {}});
        for (const auto a : {wb::OsDropAction::Begin, wb::OsDropAction::Move})
            f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{a, at, {}});
        f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Text, at, typed});
        f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Complete, at, {}});
        CHECK_THROWS_WITH(f.ctx.update(0), "check");
        CHECK(text.text().empty());
        CHECK(df.format() == "DD/MM/YYYY");  // until the next layout, as after any deletion
        text.setValidator({});
        f.frame();
        CHECK(df.format() == "MM/DD/YYYY");
    }
    SUBCASE("a composition given up before the change says nothing about later text") {
        const auto run = [&](const std::string& before, bool heard) {
            f.retype(text, before);
            text.selectAll();
            f.compose("0");
            f.compose("");
            f.ctx.setRegion(monthFirst);
            if (heard) f.frame();
            f.type(typed);
            isMarch();
        };
        SUBCASE("in an empty field") { run("", false); }
        SUBCASE("in an empty field, a frame later") { run("", true); }
        SUBCASE("over an entry") { run("05/", false); }
        SUBCASE("over an entry, a frame later") { run("05/", true); }
    }
    SUBCASE("a part replaced is still the old entry") {
        entry("05/03/2027", monthFirst);
        text.setSelection(0, 9);
        f.type("06/03/202");
        CHECK(df.format() == "DD/MM/YYYY");
        f.key(Key::Enter);
        CHECK(df.date() == Date{2027, 3, 6});
    }
    SUBCASE("undo brings the old entry back in its format, redo the new one") {
        entry("05/03/2027", monthFirst);
        f.type(typed);
        f.shortcut(Key::Z);
        CHECK(text.text() == "05/03/2027");
        CHECK(df.format() == "DD/MM/YYYY");
        SUBCASE("undone") {
            f.key(Key::Enter);
            CHECK(df.date() == kMarch);
        }
        SUBCASE("redone") {
            f.shortcut(Key::Z, true);
            isMarch();
        }
    }
    SUBCASE("undo after a deletion") {
        entry("05/03/2027", monthFirst);
        f.key(Key::Backspace);
        CHECK(df.format() == "MM/DD/YYYY");
        f.shortcut(Key::Z);
        CHECK(text.text() == "05/03/2027");
        f.key(Key::Enter);
        CHECK(df.date() == kMarch);
    }
    SUBCASE("undo to the date shown before writes it in the new format") {
        df.setDate(kMay);
        text.focus();
        text.selectAll();
        f.type("1");
        f.set(monthFirst);
        text.selectAll();
        f.type("2");
        f.shortcut(Key::Z);
        CHECK(text.text() == "1");
        f.shortcut(Key::Z);
        CHECK(text.text() == "05/03/2027");
        CHECK(df.format() == "MM/DD/YYYY");
        f.key(Key::Enter);
        CHECK(df.date() == kMay);
    }
    SUBCASE("an entry that looks like the date shown before") {
        df.setDate(kMay);
        SUBCASE("typed over an entry") { entry("1", monthFirst); }
        SUBCASE("typed after a deletion") {
            entry("1", monthFirst);
            f.key(Key::Backspace);
        }
        f.type(typed);
        f.set(Strings{});  // it is no date shown: a change must not write the old one over it
        isMarch();
    }
    SUBCASE("the app's format stays") {
        df.setFormat("DD/MM/YYYY");
        entry("05/", monthFirst);
        f.type(typed);
        f.key(Key::Enter);
        CHECK(df.date() == kMay);
    }
}

TEST_CASE("date texts can be reordered") {
    Names restore;
    Fixture f;
    auto& cal = f.col.add<wb::Calendar>(Date{2026, 12, 22});
    auto& df = f.col.add<wb::DateField>(Date{2026, 5, 24});
    auto& tf = f.col.add<wb::TimeField>(wb::TimeOfDay{14, 5, 0});
    tf.setShowSeconds(true).setTwelveHour(true);
    f.frame();
    const std::uint32_t cell = 23;  // part 0 is the calendar itself
    REQUIRE(cal.cellDate(22) == Date{2026, 12, 22});

    SUBCASE("English is as it was") {
        CHECK(f.node(cal).name == "Calendar");
        CHECK(f.value(cal) == "Tuesday 22 December 2026");
        CHECK(calendarTitle(f, cal) == "December 2026");
        CHECK(f.node(cal, cell).name == "Tuesday 22 December 2026");
        CHECK(f.node(cal.previousButton()).name == "Previous month");
        CHECK(f.node(cal.nextButton()).name == "Next month");
        CHECK(f.node(df.button()).name == "Choose date");
        CHECK(f.node(df.textField()).name == "Date");
        CHECK(f.node(tf).name == "Time");
    }
    SUBCASE("the calendar's title and days") {
        std::set<std::string> shaped;
        f.ctx.setFontProvider(std::make_unique<SpyFont>(&shaped));
        wb::setDateNames(Names::polish());
        Strings s;
        put(s, StringId::CalendarName, "Kalendarz");
        put(s, StringId::CalendarTitle, "{year}. {month}");
        put(s, StringId::CalendarDay, "{day} {month} {year}, {weekday}");
        put(s, StringId::CalendarPreviousMonth, "Poprzedni");
        put(s, StringId::CalendarNextMonth, "Nast\u0119pny");
        f.set(s);
        f.ctx.paintWindow(f.win);
        CHECK(f.node(cal).name == "Kalendarz");
        CHECK(calendarTitle(f, cal) == "2026. grudzie\u0144");
        CHECK(shaped.contains("2026. grudzie\u0144"));
        CHECK(shaped.contains("pon"));
        CHECK(f.value(cal) == "22 grudnia 2026, wtorek");
        CHECK(f.node(cal, cell).name == "22 grudnia 2026, wtorek");
        CHECK(f.node(cal.previousButton()).name == "Poprzedni");
        CHECK(f.node(cal.nextButton()).name == "Nast\u0119pny");
        // A calendar made later, and a name the app gave a button.
        auto& late = f.col.add<wb::Calendar>(Date{2026, 12, 22});
        cal.nextButton().setAccessibleName("Next month");
        f.frame();
        CHECK(f.node(late.previousButton()).name == "Poprzedni");
        f.set(Strings{});
        CHECK(f.node(late.previousButton()).name == "Previous month");
        f.set(s);
        CHECK(f.node(cal.nextButton()).name == "Next month");
    }
    SUBCASE("a date and a time field") {
        Strings s;
        put(s, StringId::DateName, "Data");
        put(s, StringId::DateChoose, "Wybierz");
        put(s, StringId::TimeName, "Czas");
        put(s, StringId::TimeHours, "Godziny");
        put(s, StringId::TimeMinutes, "Minuty");
        put(s, StringId::TimeSeconds, "Sekundy");
        put(s, StringId::TimeAmPm, "Pora");
        const auto parts = [&] {
            Texts out;
            for (int i = 0; i < tf.segmentCount(); ++i) {
                tf.setCurrentSegment(i);
                f.frame();
                out.push_back(f.node(tf).description);
            }
            return out;
        };
        CHECK(parts() == Texts{"Hours", "Minutes", "Seconds", "AM/PM"});
        f.set(s);
        CHECK(f.node(df.button()).name == "Wybierz");
        CHECK(f.node(df.textField()).name == "Data");
        CHECK(f.node(tf).name == "Czas");
        CHECK(parts() == Texts{"Godziny", "Minuty", "Sekundy", "Pora"});
    }
    SUBCASE("the date errors, rebuilt on a change") {
        Strings s;
        put(s, StringId::DateErrorNotADate, "{date} oczekiwane");
        put(s, StringId::DateErrorTooEarly, "Przed {date}");
        put(s, StringId::DateErrorTooLate, "Po {date}");
        df.setRange(Date{2026, 1, 2}, Date{2026, 11, 30});
        wb::TextField& text = df.textField();
        const std::string year = std::to_string(Date::today().year);
        const auto refuse = [&](const std::string& typed, const std::string& english, const std::string& translated,
                                const std::string& shown, const std::string& reasonYear) {
            f.set(Region{});
            f.set(Strings{});
            f.retype(text, typed);
            f.key(Key::Enter);
            for (const wb::Widget* w : {static_cast<const wb::Widget*>(&text), static_cast<const wb::Widget*>(&df)}) {
                CHECK(w->invalidReason() == english);
            }
            f.set(s);
            CHECK(text.invalidReason() == translated);
            CHECK(df.invalidReason() == translated);
            f.set(kGerman);
            // The text is still an entry in the format it was typed in, so its dates are too.
            CHECK(text.invalidReason() == translated);
            CHECK(df.invalidReason() == translated);
            CHECK(text.text() == typed);
            CHECK(df.date() == Date{2026, 5, 24});
            f.set(Strings{});
            CHECK(text.invalidReason() == english);
            // The same text typed in the region.
            df.setDate(df.date());
            f.retype(text, shown);
            f.key(Key::Enter);
            f.set(s);
            CHECK(text.text() == shown);
            CHECK(df.invalidReason().contains("." + reasonYear));
        };
        refuse("2026-", "Not a date (expected " + year + "-12-31)", year + "-12-31 oczekiwane",
               "2026.", year);
        refuse("2026-01-01", "Before the earliest date 2026-01-02", "Przed 2026-01-02", "01.01.2026", "2026");
        refuse("2026-12-01", "After the latest date 2026-11-30", "Po 2026-11-30", "01.12.2026", "2026");

        // The app's reason stays, also when it says what the library's does.
        df.setInvalidReason(df.invalidReason());
        text.setInvalidReason(text.invalidReason());
        f.set(Strings{});
        CHECK(df.invalidReason() == "Po 30.11.2026");
        CHECK(text.invalidReason() == "Po 30.11.2026");
        // A new refusal rules the text field again.
        f.key(Key::Backspace);
        f.key(Key::Enter);
        CHECK(text.invalidReason() == "Not a date (expected 31.12." + year + ")");
        CHECK(df.invalidReason() == "Po 30.11.2026");
        f.set(s);
        CHECK(text.invalidReason() == "31.12." + year + " oczekiwane");
        f.retype(text, "01.06.2026");
        f.key(Key::Enter);
        CHECK(text.invalidReason().empty());
        CHECK(df.invalidReason() == "Po 30.11.2026");
        // Cleared, it leaves nothing for a language change to bring back.
        df.setInvalidReason({});
        f.set(Strings{});
        CHECK(text.invalidReason().empty());
        CHECK(df.invalidReason().empty());
    }
}

TEST_CASE("a time field's reason follows the language and the AM/PM names") {
    Names restore;
    Fixture f;
    auto& tf = f.col.add<wb::TimeField>();
    tf.setTwelveHour(true).setRange(wb::TimeOfDay{9, 0, 0}, wb::TimeOfDay{17, 30, 0});
    f.frame();
    tf.focus();
    f.frame();
    const auto type = [&](const char* text) {
        f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{text});
        f.frame();
    };
    Strings s;
    put(s, StringId::TimeErrorTooEarly, "Przed {time}");
    put(s, StringId::TimeErrorTooLate, "Po {time}");
    put(s, StringId::TimeErrorOutside, "Od {earliest} do {latest}");
    put(s, StringId::TimeMinutes, "Minuty");
    put(s, StringId::TimeInvalid, "{reason} ({segment})");
    type("8");
    CHECK(tf.invalidReason() == "Before the earliest time 9:00 AM");
    f.set(s);
    CHECK(tf.invalidReason() == "Przed 9:00 AM");
    CHECK(f.node(tf).description == "Przed 9:00 AM (Minuty)");
    CHECK(tf.text() == "8:00 AM");  // the entry stays
    wb::DateNames names = wb::dateNames();
    names.amPm = {"rano", "wieczorem"};
    wb::setDateNames(names);
    f.set(kGerman);
    CHECK(tf.invalidReason() == "Przed 9:00 rano");
    tf.setRange(wb::TimeOfDay{22, 0, 0}, wb::TimeOfDay{6, 0, 0});
    tf.setCurrentSegment(0);
    type("8");
    CHECK(tf.invalidReason() == "Od 10:00 wieczorem do 6:00 rano");
    f.set(Strings{});
    CHECK(tf.invalidReason() == "Not between 10:00 wieczorem and 6:00 rano");
    // The app's own stays, also when it says the same.
    tf.setInvalidReason(tf.invalidReason());
    f.set(s);
    CHECK(tf.invalidReason() == "Not between 10:00 wieczorem and 6:00 rano");
    tf.setTime(std::nullopt);
    CHECK(tf.invalidReason() == "Not between 10:00 wieczorem and 6:00 rano");
}

TEST_CASE("a date that nobody touched outlives another context's date names") {
    Names restore;
    Fixture f;
    wb::DateNames croatian;
    croatian.monthsInDate[9] = "listopada";
    croatian.months[9] = "listopad";
    wb::DateNames polish = Names::polish();
    polish.months[10] = "listopad";
    polish.monthsInDate[10] = "listopada";
    Date day{2026, 3, 5};
    std::string shown = "5 March 2026";
    wb::DateNames theirs = polish;
    theirs.months[2] = "marzec";
    SUBCASE("a name that is gone") {}
    SUBCASE("a name of another month") {
        wb::setDateNames(croatian);
        day = {2026, 10, 5};
        shown = "5 listopada 2026";
    }
    auto& df = f.col.add<wb::DateField>(day);
    df.setFormat("D MMMM YYYY");
    auto& other = f.col.add<wb::Button>("other");
    int signals = 0;
    df.onDateChanged([&](std::optional<Date>) { ++signals; });
    f.frame();
    REQUIRE(df.textField().text() == shown);
    df.textField().focus();
    f.frame();

    wb::Context second;
    wb::setDateNames(theirs);
    second.setStrings({});
    second.update(0);
    const auto unchanged = [&] {
        CHECK(df.date() == day);
        CHECK(df.textField().text() == shown);
        CHECK(df.invalidReason().empty());
        CHECK(df.textField().invalidReason().empty());
        CHECK(signals == 0);
    };
    f.key(Key::Enter);
    unchanged();
    other.focus();
    f.frame();
    unchanged();
    df.open();
    f.frame();
    REQUIRE(df.isOpen());
    CHECK(df.calendar()->date() == day);
    unchanged();
    df.close();
    f.frame();

    // An entry is read as ever, and the old text typed back is none.
    f.retype(df.textField(), "2026");
    f.key(Key::Enter);
    CHECK_FALSE(df.invalidReason().empty());
    f.retype(df.textField(), shown);
    f.key(Key::Enter);
    unchanged();
}

TEST_CASE("a day pressed in a calendar is the day chosen, whatever moves under the pointer") {
    Fixture f;
    constexpr Date kDay{2026, 12, 22}, kPressed{2026, 12, 9};  // a Tuesday and a Wednesday
    auto& cal = f.col.add<wb::Calendar>(kDay);
    f.frame();
    int signals = 0;
    cal.onDateChanged([&](Date) { ++signals; });
    cal.onDateActivated([&](Date) { ++signals; });
    const auto placeOf = [&](Date d) {
        for (int i = 0; i < wb::Calendar::kCells; ++i)
            if (cal.cellDate(i) == d) return cal.cellRect(i).center();
        FAIL("the day is not on the page");
        return wb::Vec2{};
    };
    const wb::Vec2 at = placeOf(kPressed);
    f.pointer(PointerAction::Down, at);
    SUBCASE("the region's first weekday") { f.set({.firstWeekday = 6}); }
    SUBCASE("the app's first weekday") { cal.setFirstWeekday(3); }
    SUBCASE("the month") { cal.setVisibleMonth(2027, 1); }
    SUBCASE("released on the day where it is now") {
        f.set({.firstWeekday = 6});
        const wb::Vec2 now = placeOf(kPressed);
        REQUIRE(now.x != at.x);
        f.pointer(PointerAction::Move, now);
        f.pointer(PointerAction::Up, now);
        CHECK(cal.date() == kPressed);
        CHECK(signals == 1);
        return;
    }
    f.pointer(PointerAction::Up, at);
    CHECK(cal.date() == kDay);
    CHECK(signals == 0);
    // The next press is one like any other.
    cal.setVisibleMonth(2026, 12);
    const wb::Vec2 now = placeOf(kPressed);
    f.pointer(PointerAction::Down, now);
    f.pointer(PointerAction::Up, now);
    CHECK(cal.date() == kPressed);
    CHECK(signals == 1);
}

TEST_CASE("setDateNames is picked up by setStrings") {
    Names restore;
    Fixture f;
    std::set<std::string> shaped;
    f.ctx.setFontProvider(std::make_unique<SpyFont>(&shaped));
    auto& cal = f.col.add<wb::Calendar>(Date{2026, 12, 22});
    auto& df = f.col.add<wb::DateField>(Date{2026, 5, 24});
    df.setFormat("D MMMM YYYY");
    auto& tf = f.col.add<wb::TimeField>(wb::TimeOfDay{14, 5, 0});
    tf.setTwelveHour(true);
    f.frame();
    REQUIRE(df.textField().text() == "24 May 2026");
    const auto check = [&] {
        f.ctx.paintWindow(f.win);
        CHECK(shaped.contains("grudzie\u0144 2026"));
        CHECK(shaped.contains("wieczorem"));
        CHECK(f.value(cal) == "wtorek 22 grudnia 2026");
        CHECK(df.textField().text() == "24 maja 2026");
        CHECK(f.value(df.textField()) == "24 maja 2026");
        CHECK(f.value(tf) == "2:05 wieczorem");
        CHECK(df.date() == Date{2026, 5, 24});
    };
    wb::setDateNames(Names::polish());
    SUBCASE("") {
        f.set(Strings{});
        check();
    }
    SUBCASE("and by setRegion") {
        f.set({.firstWeekday = 6});
        check();
    }
    SUBCASE("after a commit in between") {
        // The old text does not read with the new names, but it is no entry.
        df.textField().focus();
        f.key(Key::Enter);
        CHECK(df.invalidReason().empty());
        CHECK(df.textField().text() == "24 May 2026");
        CHECK(df.date() == Date{2026, 5, 24});
        f.set(Strings{});
        check();
        CHECK(df.invalidReason().empty());
        CHECK(df.textField().invalidReason().empty());
    }
    // Typed as it stands in a date, and alone.
    f.retype(df.textField(), "3 grudnia 2026");
    CHECK(df.textField().text() == "3 grudnia 2026");  // its letters pass the filter
    f.key(Key::Enter);
    CHECK(df.date() == Date{2026, 12, 3});
    f.retype(df.textField(), "4 MAJ 2026");
    f.key(Key::Enter);
    CHECK(df.date() == Date{2026, 5, 4});
    CHECK(df.textField().text() == "4 maja 2026");
}
