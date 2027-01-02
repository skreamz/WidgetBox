#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/calendar.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/date_field.hpp"
#include "widgetbox/date_time.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/test_driver.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widgets.hpp"

// Task 7 of gap batch 7: DateField (a text field with a Calendar popup) and TimeField (a
// segmented time editor).

namespace {

using wb::Date;
using wb::TimeOfDay;
using Times = std::vector<std::optional<TimeOfDay>>;

wb::AccessInfo describe(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info;
}

// A window with a DateField and a Button after it (to take focus away), the field focused,
// every dateChanged recorded.
struct DateFixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{500, 500}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::DateField& df = col.add<wb::DateField>(Date{2026, 12, 22});
    wb::Button& other = col.add<wb::Button>("Other");
    std::vector<std::optional<Date>> changed;

    DateFixture() {
        df.onDateChanged([this](std::optional<Date> d) { changed.push_back(d); });
        ctx.update(0);
        df.textField().focus();
        ctx.update(0);
    }
    void key(wb::Key k, wb::Modifiers mods = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, mods});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, mods});
        ctx.update(0);
    }
    void type(const std::string& s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{s});
        ctx.update(0);
    }
    // Replaces the text field's text as the user would: select all, then type.
    void retype(const std::string& s) {
        df.textField().selectAll();
        key(wb::Key::Backspace);
        if (!s.empty()) type(s);
    }
    void click(wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p});
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p});
        ctx.update(0);
        ctx.update(1.0);  // apart from the next click
    }
};

// A window with a focused TimeField, every timeChanged recorded.
struct TimeFixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::TimeField& tf = win.root().add<wb::Column>().add<wb::TimeField>(TimeOfDay{14, 5, 0});
    Times changed;

    TimeFixture() {
        tf.onTimeChanged([this](std::optional<TimeOfDay> t) { changed.push_back(t); });
        ctx.update(0);
        tf.focus();
        ctx.update(0);
    }
    void key(wb::Key k, wb::Modifiers mods = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, mods});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, mods});
        ctx.update(0);
    }
    void type(const std::string& s, double dt = 0) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{s});
        ctx.update(dt);
    }
};

}  // namespace

// --- DateField -----------------------------------------------------------------------------------

TEST_CASE("DateField: setDate, setFormat and the defaults, emitting nothing") {
    DateFixture f;
    CHECK(f.df.typeName() == "DateField");
    CHECK(f.df.format() == "YYYY-MM-DD");
    CHECK(f.df.date() == Date{2026, 12, 22});
    CHECK(f.df.textField().text() == "2026-12-22");
    CHECK(f.df.textField().hasFocus());
    CHECK_FALSE(f.df.button().isFocusable());
    CHECK(f.df.calendar() == nullptr);
    f.df.setDate(Date{2027, 1, 5});
    CHECK(f.df.textField().text() == "2027-01-05");
    f.df.setDate(Date{2027, 2, 30});  // invalid: ignored
    CHECK(f.df.date() == Date{2027, 1, 5});
    f.df.setDate(std::nullopt);
    CHECK(f.df.textField().text().empty());
    CHECK_FALSE(f.df.date().has_value());
    f.df.setDate(Date{2026, 3, 4});
    CHECK(f.changed.empty());
    // The measured size is the field's plus the gap and the button.
    const wb::Size fieldSize = f.df.textField().measure({500, 500});
    const wb::Size size = f.df.measure({500, 500});
    CHECK(size.w == doctest::Approx(fieldSize.w + wb::DateField::kGap + wb::DateField::kButtonWidth));
    CHECK(size.h >= fieldSize.h);
    CHECK(f.df.button().bounds().h == doctest::Approx(f.df.textField().bounds().h));
}

TEST_CASE("DateField: typed text commits on Enter and on focus loss") {
    DateFixture f;
    f.retype("2026-03-04");
    CHECK(f.changed.empty());  // typing alone commits nothing
    f.key(wb::Key::Enter);
    REQUIRE(f.changed.size() == 1);
    CHECK(f.changed[0] == Date{2026, 3, 4});
    CHECK(f.df.date() == Date{2026, 3, 4});
    f.key(wb::Key::Enter);  // the same date again: nothing
    CHECK(f.changed.size() == 1);

    // Focus leaving the field commits.
    f.retype("2026-05-06");
    f.other.focus();
    f.ctx.update(0);
    REQUIRE(f.changed.size() == 2);
    CHECK(f.changed[1] == Date{2026, 5, 6});

    // An empty field commits nullopt.
    f.df.textField().focus();
    f.ctx.update(0);
    f.retype("");
    f.key(wb::Key::Enter);
    REQUIRE(f.changed.size() == 3);
    CHECK_FALSE(f.changed[2].has_value());
    CHECK_FALSE(f.df.date().has_value());
}

TEST_CASE("DateField: the filter keeps typing to the pattern's characters") {
    DateFixture f;
    int rejected = 0;
    f.df.textField().rejected.connect([&] { ++rejected; });
    f.retype("");
    for (const char* c : {"2", "0", "2", "6", "x", "-", "0", "a", "1", "/"}) f.type(c);
    CHECK(f.df.textField().text() == "2026-01");
    CHECK(rejected == 3);
    f.df.setFormat("DD/MM/YYYY");
    f.retype("");
    for (const char* c : {"0", "1", "-", "0", "2", "/"}) f.type(c);
    CHECK(f.df.textField().text() == "0102/");
}

TEST_CASE("DateField: text that does not parse is invalid and commits nothing") {
    DateFixture f;
    using S = wb::WidgetState;
    CHECK(f.df.invalidReason().empty());
    f.retype("2026-02-30");
    f.key(wb::Key::Enter);
    CHECK(f.changed.empty());
    CHECK(f.df.date() == Date{2026, 12, 22});
    CHECK_FALSE(f.df.invalidReason().empty());
    CHECK(f.df.textField().state().has(S::Invalid));
    CHECK(f.df.state().has(S::Invalid));
    const std::string example = Date{Date::today().year, 12, 31}.toIso();
    CHECK(f.df.textField().invalidReason() == "Not a date (expected " + example + ")");
    CHECK(describe(f.df.textField()).description == "Not a date (expected " + example + ")");
    CHECK(f.df.textField().text() == "2026-02-30");  // the text stays for the user to fix

    // Text that commits clears it.
    f.retype("2026-02-28");
    f.key(wb::Key::Enter);
    REQUIRE(f.changed.size() == 1);
    CHECK(f.df.invalidReason().empty());
    CHECK_FALSE(f.df.textField().state().has(S::Invalid));
    CHECK(describe(f.df.textField()).description.empty());

    // So does setDate.
    f.retype("20");
    f.key(wb::Key::Enter);
    CHECK_FALSE(f.df.invalidReason().empty());
    f.df.setDate(Date{2026, 1, 1});
    CHECK(f.df.invalidReason().empty());
}

TEST_CASE("DateField: its own invalid reason is the text field's, and leaves other writers' alone") {
    DateFixture f;
    using S = wb::WidgetState;
    f.retype("2026-02-30");
    f.key(wb::Key::Enter);
    const std::string reason = f.df.textField().invalidReason();
    REQUIRE_FALSE(reason.empty());
    CHECK(f.df.invalidReason() == reason);
    CHECK(f.df.state().has(S::Invalid));
    f.retype("2026-02-28");
    f.key(wb::Key::Enter);
    CHECK(f.df.invalidReason().empty());
    CHECK_FALSE(f.df.state().has(S::Invalid));

    // A reason the app gives the DateField itself: invalid commits do not replace it and
    // commits that succeed do not clear it, while the text field still says why.
    f.df.setInvalidReason("Booked out");
    f.retype("2026-02-31");
    f.key(wb::Key::Enter);
    CHECK(f.df.invalidReason() == "Booked out");
    CHECK(f.df.textField().invalidReason() == reason);
    f.retype("2026-03-01");
    f.key(wb::Key::Enter);
    CHECK(f.df.invalidReason() == "Booked out");
    CHECK(f.df.state().has(S::Invalid));
    CHECK(f.df.textField().invalidReason().empty());
    f.df.setDate(Date{2026, 3, 2});
    CHECK(f.df.invalidReason() == "Booked out");
    f.df.setInvalidReason({});
    CHECK_FALSE(f.df.state().has(S::Invalid));

    // A reason another writer gives the text field outlives the DateField's next good commit.
    f.df.textField().setInvalidReason("Taken");
    f.retype("2026-03-03");
    f.key(wb::Key::Enter);
    CHECK(f.df.textField().invalidReason() == "Taken");
    CHECK(f.df.invalidReason().empty());
}

TEST_CASE("DateField: the built-in themes draw an invalid text field in the danger colour") {
    for (const auto& theme : {wb::themes::dark(), wb::themes::light(), wb::themes::editorDark(),
                              wb::themes::editorLight()}) {
        const wb::Color danger = theme->tokens().palette.danger;
        using S = wb::WidgetState;
        for (const char* type : {"TextField", "NumberField", "ComboBox"}) {
            CAPTURE(type);
            CHECK(theme->resolve(type, "", S::Invalid).border == danger);
            // Focus and hover do not hide it.
            CHECK(theme->resolve(type, "", S::Invalid | S::Focused | S::Hovered).border == danger);
            CHECK(theme->resolve(type, "", {}).border != danger);
        }
        CHECK(theme->resolve("DateFieldButton", "", S::Disabled).foreground == theme->tokens().palette.textMuted);
        const wb::Style seg = theme->resolve("TimeField", "", {}, "segment");
        CHECK(theme->resolve("TimeField", "", S::Focused, "segment").background != seg.background);
    }
    // Theme files name the state :invalid.
    const wb::ThemeParseResult r = wb::parseTheme("TextField:invalid { border-color: #ff0000 }");
    REQUIRE(r.ok());
    CHECK(r.theme->resolve("TextField", "", wb::WidgetState::Invalid).border == wb::Color::fromHex(0xFF0000FF));
}

TEST_CASE("DateField: a custom format") {
    DateFixture f;
    f.df.setFormat("D MMMM YYYY");
    CHECK(f.df.textField().text() == "22 December 2026");
    f.retype("5 march 2027");
    CHECK(f.df.textField().text() == "5 march 2027");  // letters pass the filter
    f.key(wb::Key::Enter);
    REQUIRE(f.changed.size() == 1);
    CHECK(f.changed[0] == Date{2027, 3, 5});
    CHECK(f.df.textField().text() == "5 March 2027");  // rewritten as the format writes it
    f.retype("2027-03-05");
    f.key(wb::Key::Enter);
    CHECK_FALSE(f.df.invalidReason().empty());
    CHECK(f.df.textField().invalidReason() ==
          "Not a date (expected 31 December " + std::to_string(Date::today().year) + ")");
    f.df.setFormat("DD.MM.YYYY");
    CHECK(f.df.invalidReason().empty());
    CHECK(f.df.textField().text() == "05.03.2027");
}

TEST_CASE("DateField: a range") {
    DateFixture f;
    f.df.setRange(Date{2026, 12, 31}, Date{2026, 1, 1});  // swapped
    CHECK(f.df.minimum() == Date{2026, 1, 1});
    CHECK(f.df.maximum() == Date{2026, 12, 31});
    f.retype("2025-12-31");
    f.key(wb::Key::Enter);
    CHECK(f.changed.empty());
    CHECK_FALSE(f.df.invalidReason().empty());
    CHECK(describe(f.df.textField()).description == "Before the earliest date 2026-01-01");
    f.retype("2027-01-01");
    f.key(wb::Key::Enter);
    CHECK(f.changed.empty());
    CHECK(describe(f.df.textField()).description == "After the latest date 2026-12-31");
    f.retype("2026-12-31");
    f.key(wb::Key::Enter);
    REQUIRE(f.changed.size() == 1);
    CHECK(f.df.invalidReason().empty());
    // A narrower range clamps the date silently.
    f.df.setRange(Date{2026, 2, 1}, Date{2026, 6, 30});
    CHECK(f.df.date() == Date{2026, 6, 30});
    CHECK(f.df.textField().text() == "2026-06-30");
    CHECK(f.changed.size() == 1);
    // The popup's Calendar has the range.
    f.df.open();
    f.ctx.update(0);
    REQUIRE(f.df.calendar() != nullptr);
    CHECK(f.df.calendar()->minimum() == Date{2026, 2, 1});
    CHECK(f.df.calendar()->maximum() == Date{2026, 6, 30});
}

TEST_CASE("DateField: the popup picks a date") {
    DateFixture f;
    f.click(f.df.button().bounds().center());
    REQUIRE(f.df.isOpen());
    wb::Calendar* cal = f.df.calendar();
    REQUIRE(cal != nullptr);
    CHECK(cal->hasFocus());
    CHECK(cal->date() == Date{2026, 12, 22});
    // Arrows only move the selection.
    f.key(wb::Key::Right);
    CHECK(cal->date() == Date{2026, 12, 23});
    CHECK(f.changed.empty());
    CHECK(f.df.isOpen());
    // Enter commits it, closes the popup and gives focus back to the text field.
    f.key(wb::Key::Enter);
    CHECK_FALSE(f.df.isOpen());
    REQUIRE(f.changed.size() == 1);
    CHECK(f.changed[0] == Date{2026, 12, 23});
    CHECK(f.df.textField().text() == "2026-12-23");
    CHECK(f.df.textField().hasFocus());

    // F4 opens it from the keyboard; a click on another day commits that day.
    f.key(wb::Key::F4);
    REQUIRE(f.df.isOpen());
    cal = f.df.calendar();
    CHECK(cal->date() == Date{2026, 12, 23});
    int cell = -1;
    for (int i = 0; i < wb::Calendar::kCells; ++i)
        if (cal->cellDate(i) == Date{2026, 12, 10}) cell = i;
    REQUIRE(cell >= 0);
    f.click(cal->mapToWindow(cal->cellRect(cell).center()));
    CHECK_FALSE(f.df.isOpen());
    REQUIRE(f.changed.size() == 2);
    CHECK(f.changed[1] == Date{2026, 12, 10});
    CHECK(f.df.textField().hasFocus());

    // Alt+Down opens it too; Enter on the date shown commits nothing new.
    f.key(wb::Key::Down, wb::Modifiers{.alt = true});
    REQUIRE(f.df.isOpen());
    f.key(wb::Key::Enter);
    CHECK_FALSE(f.df.isOpen());
    CHECK(f.changed.size() == 2);
}

TEST_CASE("DateField: opening commits the typed text, and an empty field opens on today") {
    DateFixture f;
    f.retype("2026-07-04");
    f.df.open();
    f.ctx.update(0);
    REQUIRE(f.changed.size() == 1);
    CHECK(f.changed[0] == Date{2026, 7, 4});
    CHECK(f.df.calendar()->date() == Date{2026, 7, 4});
    f.df.close();
    f.ctx.update(0);
    f.df.setDate(std::nullopt);
    f.df.open();
    f.ctx.update(0);
    CHECK(f.df.calendar()->date() == Date::today());
}

TEST_CASE("DateField: Escape or a press outside closes the popup and commits nothing") {
    DateFixture f;
    f.key(wb::Key::Down, wb::Modifiers{.alt = true});
    REQUIRE(f.df.isOpen());
    f.key(wb::Key::Right);
    f.key(wb::Key::Escape);
    CHECK_FALSE(f.df.isOpen());
    CHECK(f.changed.empty());
    CHECK(f.df.date() == Date{2026, 12, 22});
    CHECK(f.df.textField().text() == "2026-12-22");
    CHECK(f.df.textField().hasFocus());

    f.df.open();
    f.ctx.update(0);
    REQUIRE(f.df.isOpen());
    f.key(wb::Key::Left);
    f.click({490, 490});  // empty window space, outside the popup
    CHECK_FALSE(f.df.isOpen());
    CHECK(f.changed.empty());
    CHECK(f.df.date() == Date{2026, 12, 22});
}

TEST_CASE("DateField: Down opens the popup, F4, Alt+Up and Alt+Down close it without committing") {
    DateFixture f;
    f.key(wb::Key::Down);
    REQUIRE(f.df.isOpen());
    f.key(wb::Key::Right);
    f.key(wb::Key::F4);
    CHECK_FALSE(f.df.isOpen());
    CHECK(f.df.textField().hasFocus());
    for (const wb::Key k : {wb::Key::Up, wb::Key::Down}) {
        f.key(wb::Key::F4);
        REQUIRE(f.df.isOpen());
        f.key(wb::Key::Right);
        f.key(k, wb::Modifiers{.alt = true});
        CHECK_FALSE(f.df.isOpen());
        CHECK(f.df.textField().hasFocus());
    }
    CHECK(f.changed.empty());
    CHECK(f.df.date() == Date{2026, 12, 22});
}

TEST_CASE("DateField: a read-only text field never opens the popup") {
    DateFixture f;
    f.df.textField().setReadOnly(true);
    f.key(wb::Key::Down);
    f.key(wb::Key::F4);
    f.key(wb::Key::Down, wb::Modifiers{.alt = true});
    f.df.open();
    f.click(f.df.button().bounds().center());
    CHECK_FALSE(f.df.isOpen());
    CHECK_FALSE(describe(f.df.textField()).actions.has(wb::AccessAction::Expand));
}

TEST_CASE("DateField: focus loss with text that does not parse commits nothing") {
    DateFixture f;
    f.retype("2026-13-01");
    f.other.focus();
    f.ctx.update(0);
    CHECK(f.changed.empty());
    CHECK_FALSE(f.df.invalidReason().empty());
    CHECK(f.df.date() == Date{2026, 12, 22});
    CHECK(f.df.textField().text() == "2026-13-01");
}

TEST_CASE("DateField: a dateChanged slot may destroy the field") {
    SUBCASE("from Enter") {
        DateFixture f;
        bool gone = false;
        f.df.destroyed.connect([&] { gone = true; });
        f.df.onDateChanged([&](std::optional<Date>) { f.df.remove(wb::Transition::Immediate); });
        f.retype("2026-01-02");
        f.key(wb::Key::Enter);
        f.ctx.update(0);
        CHECK(gone);
    }
    SUBCASE("from the popup") {
        DateFixture f;
        bool gone = false;
        f.df.destroyed.connect([&] { gone = true; });
        f.df.onDateChanged([&](std::optional<Date>) { f.df.remove(wb::Transition::Immediate); });
        f.df.open();
        f.ctx.update(0);
        f.key(wb::Key::Right);
        f.key(wb::Key::Enter);
        f.ctx.update(0);
        CHECK(gone);
        f.ctx.update(0);
    }
    SUBCASE("destroyed while the popup is open") {
        DateFixture f;
        f.df.open();
        f.ctx.update(0);
        REQUIRE(f.df.isOpen());
        // The overlay holds one popup with a Calendar, and none after the field is gone.
        const auto popups = [&] {
            int n = 0;
            for (const auto& child : f.win.overlay().children())
                if (auto* p = dynamic_cast<wb::Popup*>(child.get()))
                    for (const auto& inner : p->children())
                        if (dynamic_cast<wb::Calendar*>(inner.get())) ++n;
            return n;
        };
        CHECK(popups() == 1);
        f.df.remove(wb::Transition::Immediate);
        f.ctx.update(0);
        CHECK(popups() == 0);
        f.key(wb::Key::Enter);  // nothing left to commit to
    }
}

// --- TimeField -----------------------------------------------------------------------------------

TEST_CASE("TimeField: defaults and setters emit nothing") {
    TimeFixture f;
    CHECK(f.tf.typeName() == "TimeField");
    CHECK(f.tf.isFocusable());
    CHECK(f.tf.text() == "14:05");
    CHECK(f.tf.segmentCount() == 2);
    CHECK(f.tf.currentSegment() == 0);
    f.tf.setShowSeconds(true);
    CHECK(f.tf.text() == "14:05:00");
    CHECK(f.tf.segmentCount() == 3);
    f.tf.setTime(TimeOfDay{25, 0, 0});  // invalid: ignored
    CHECK(f.tf.time() == TimeOfDay{14, 5, 0});
    f.tf.setTime(TimeOfDay{9, 7, 3});
    CHECK(f.tf.text() == "09:07:03");
    f.tf.setCurrentSegment(2);
    f.tf.setShowSeconds(false);
    CHECK(f.tf.currentSegment() == 1);  // the seconds went away
    CHECK(f.changed.empty());
    const wb::Size s = f.tf.measure({400, 300});
    CHECK(s.w > 0);
    CHECK(s.h > 0);
    for (int i = 0; i < f.tf.segmentCount(); ++i) CHECK(f.tf.segmentRect(i).w > 0);
    CHECK(f.tf.segmentRect(0).x < f.tf.segmentRect(1).x);
}

TEST_CASE("TimeField: Up and Down step the current segment, wrapping with no carry") {
    TimeFixture f;
    f.tf.setTime(TimeOfDay{23, 59, 0});
    f.key(wb::Key::Up);
    CHECK(f.tf.time() == TimeOfDay{0, 59, 0});
    f.key(wb::Key::Down);
    CHECK(f.tf.time() == TimeOfDay{23, 59, 0});
    f.key(wb::Key::Right);
    CHECK(f.tf.currentSegment() == 1);
    f.key(wb::Key::Up);
    CHECK(f.tf.time() == TimeOfDay{23, 0, 0});  // the hour stays
    f.key(wb::Key::Down);
    CHECK(f.tf.time() == TimeOfDay{23, 59, 0});
    REQUIRE(f.changed.size() == 4);  // one per step
    CHECK(f.changed[0] == TimeOfDay{0, 59, 0});
    CHECK(f.changed[3] == TimeOfDay{23, 59, 0});
    // Right at the last segment stays there; Left goes back.
    f.key(wb::Key::Right);
    CHECK(f.tf.currentSegment() == 1);
    f.key(wb::Key::Left);
    CHECK(f.tf.currentSegment() == 0);
    f.key(wb::Key::Left);
    CHECK(f.tf.currentSegment() == 0);
    // The wheel steps the current segment; with Ctrl the keys are left alone.
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{f.tf.segmentRect(0).center(), {0, 1}});
    f.ctx.update(0);
    CHECK(f.tf.time() == TimeOfDay{0, 59, 0});
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{f.tf.segmentRect(0).center(), {0, -1}});
    f.ctx.update(0);
    CHECK(f.tf.time() == TimeOfDay{23, 59, 0});
    const std::size_t n = f.changed.size();
    f.key(wb::Key::Up, wb::Modifiers{.ctrl = true});
    CHECK(f.changed.size() == n);
}

TEST_CASE("TimeField: a 12-hour clock shows 00:30 as 12:30 AM") {
    TimeFixture f;
    f.tf.setTime(TimeOfDay{0, 30, 0});
    f.tf.setTwelveHour(true);
    CHECK(f.tf.text() == "12:30 AM");
    CHECK(f.tf.segmentCount() == 3);
    f.tf.setTime(TimeOfDay{13, 5, 0});
    CHECK(f.tf.text() == "1:05 PM");
    f.tf.setTime(TimeOfDay{12, 0, 0});
    CHECK(f.tf.text() == "12:00 PM");
    f.tf.setShowSeconds(true);
    CHECK(f.tf.text() == "12:00:00 PM");
    f.tf.setShowSeconds(false);
    // The hour runs 12, 1, ..., 11 and keeps its half.
    f.tf.setTime(TimeOfDay{11, 0, 0});
    f.key(wb::Key::Up);
    CHECK(f.tf.time() == TimeOfDay{0, 0, 0});
    CHECK(f.tf.text() == "12:00 AM");
    f.key(wb::Key::Down);
    CHECK(f.tf.time() == TimeOfDay{11, 0, 0});
    // The AM/PM segment switches the half with Up, Down and the A and P keys.
    f.tf.setCurrentSegment(2);
    f.key(wb::Key::Up);
    CHECK(f.tf.time() == TimeOfDay{23, 0, 0});
    CHECK(f.tf.text() == "11:00 PM");
    f.type("a");
    CHECK(f.tf.time() == TimeOfDay{11, 0, 0});
    f.type("A");  // already AM: nothing
    f.type("p");
    CHECK(f.tf.time() == TimeOfDay{23, 0, 0});
    CHECK(f.changed.size() == 5);
    // Localised names.
    f.tf.setAmPmNames("vorm.", "nachm.");
    CHECK(f.tf.text() == "11:00 nachm.");
    f.type("v");
    CHECK(f.tf.time() == TimeOfDay{11, 0, 0});
}

TEST_CASE("TimeField: AM/PM names come from DateNames until setAmPmNames") {
    const wb::DateNames saved = wb::dateNames();
    TimeFixture f;
    f.tf.setTwelveHour(true);
    f.tf.setTime(TimeOfDay{23, 0, 0});
    CHECK(f.tf.amName() == "AM");
    CHECK(f.tf.pmName() == "PM");
    wb::DateNames de = saved;
    de.amPm = {"vorm.", "nachm."};
    wb::setDateNames(de);
    CHECK(f.tf.amName() == "vorm.");
    CHECK(f.tf.text() == "11:00 nachm.");
    CHECK(f.tf.text() == f.tf.time()->format("h:mm A"));
    // A field's own names win; an empty one keeps the name before.
    f.tf.setAmPmNames("", "pm!");
    CHECK(f.tf.amName() == "vorm.");
    CHECK(f.tf.pmName() == "pm!");
    wb::setDateNames(saved);
    CHECK(f.tf.amName() == "AM");
    CHECK(f.tf.pmName() == "pm!");
}

TEST_CASE("TimeField: typed digits fill a segment and move on") {
    TimeFixture f;
    f.tf.setShowSeconds(true);
    f.type("0");
    f.type("8");
    CHECK(f.tf.time() == TimeOfDay{8, 5, 0});
    CHECK(f.tf.currentSegment() == 1);  // two digits: the next segment
    f.type("7");  // no minute starts with 7: set at once, and on
    CHECK(f.tf.time() == TimeOfDay{8, 7, 0});
    CHECK(f.tf.currentSegment() == 2);
    f.type("4");
    f.type("2");
    CHECK(f.tf.time() == TimeOfDay{8, 7, 42});
    CHECK(f.tf.currentSegment() == 2);  // the last segment stays
    // A pause ends a digit's run.
    f.tf.setCurrentSegment(0);
    f.type("1");
    CHECK(f.tf.time() == TimeOfDay{1, 7, 42});
    f.ctx.update(2.0);
    f.type("2");
    CHECK(f.tf.time() == TimeOfDay{2, 7, 42});
    CHECK(f.tf.currentSegment() == 0);
    f.type("3");  // within the pause: completes 23 and moves on
    CHECK(f.tf.time() == TimeOfDay{23, 7, 42});
    CHECK(f.tf.currentSegment() == 1);
    // Right ends the run too, and moves on.
    f.ctx.update(2.0);
    f.tf.setCurrentSegment(0);
    f.type("1");
    f.key(wb::Key::Right);
    CHECK(f.tf.currentSegment() == 1);
    f.type("5");
    CHECK(f.tf.time() == TimeOfDay{1, 5, 42});  // the 5 went into the minutes
    // A second digit past the range starts the segment again.
    f.ctx.update(2.0);
    f.tf.setCurrentSegment(0);
    f.type("2");
    f.type("7");
    CHECK(f.tf.time()->hour == 7);
    // Letters do nothing on a number segment.
    const std::size_t n = f.changed.size();
    f.type("x");
    CHECK(f.changed.size() == n);
}

TEST_CASE("TimeField: typed digits on a 12-hour clock") {
    TimeFixture f;
    f.tf.setTwelveHour(true);
    f.tf.setTime(TimeOfDay{14, 5, 0});  // 2:05 PM
    f.type("0");  // a 12-hour 0 waits for its second digit
    CHECK(f.tf.time() == TimeOfDay{14, 5, 0});
    CHECK(f.changed.empty());
    CHECK(f.tf.currentSegment() == 0);
    f.type("9");
    CHECK(f.tf.time() == TimeOfDay{21, 5, 0});  // 9 PM: the half stays
    CHECK(f.tf.currentSegment() == 1);
    f.tf.setCurrentSegment(0);
    f.type("1");
    f.type("2");
    CHECK(f.tf.time() == TimeOfDay{12, 5, 0});  // 12 PM
    f.tf.setCurrentSegment(0);
    f.ctx.update(2.0);
    f.type("1");
    f.type("3");  // 13 is past 12: the 3 starts the hour again, and moves on
    CHECK(f.tf.time() == TimeOfDay{15, 5, 0});
    CHECK(f.tf.currentSegment() == 1);
    f.tf.setCurrentSegment(0);
    f.ctx.update(2.0);
    f.type("0");
    f.ctx.update(2.0);  // a pause: the waiting 0 is dropped
    f.type("4");
    CHECK(f.tf.time() == TimeOfDay{16, 5, 0});
    CHECK(f.tf.currentSegment() == 1);
}

TEST_CASE("TimeField: a click picks a segment") {
    TimeFixture f;
    f.tf.setShowSeconds(true);
    f.ctx.update(0);
    const wb::Vec2 p = f.tf.mapToWindow(f.tf.segmentRect(2).center());
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p});
    f.ctx.update(0);
    CHECK(f.tf.currentSegment() == 2);
}

TEST_CASE("TimeField: a timeChanged slot may destroy the field") {
    TimeFixture f;
    bool gone = false;
    f.tf.destroyed.connect([&] { gone = true; });
    f.tf.onTimeChanged([&](std::optional<TimeOfDay>) { f.tf.remove(wb::Transition::Immediate); });
    f.key(wb::Key::Up);
    f.ctx.update(0);
    CHECK(gone);
}

TEST_CASE("TimeField: it starts empty and shows dashes") {
    wb::Context ctx;
    wb::Column& col = ctx.createWindow({.size{400, 300}}).root().add<wb::Column>();
    auto& tf = col.add<wb::TimeField>();
    auto& full = col.add<wb::TimeField>(TimeOfDay{14, 5, 0});
    CHECK_FALSE(tf.time().has_value());
    CHECK(tf.text().empty());
    CHECK(describe(tf).value.empty());
    CHECK(describe(tf).description == "Hours");
    CHECK(tf.clearable());
    CHECK_FALSE(tf.earliest().has_value());
    CHECK_FALSE(tf.latest().has_value());
    CHECK_FALSE(col.add<wb::TimeField>(TimeOfDay{24, 0, 0}).time().has_value());  // invalid: none
    for (wb::TimeField* f : {&tf, &full}) f->setTwelveHour(true).setShowSeconds(true);
    CHECK(tf.text().empty());
    CHECK(tf.measure({400, 300}) == full.measure({400, 300}));  // filling it moves nothing
    full.setTime(std::nullopt);
    CHECK_FALSE(full.time().has_value());
}

TEST_CASE("TimeField: the placeholder's colour, and a refused time's border") {
    using S = wb::WidgetState;
    for (const auto& theme : {wb::themes::dark(), wb::themes::light()}) {
        const auto& palette = theme->tokens().palette;
        CHECK(theme->resolve("TimeField", "", {}, "placeholder").foreground == palette.textMuted);
        CHECK(theme->resolve("TimeField", "", S::Invalid | S::Focused | S::Hovered).border == palette.danger);
        CHECK(theme->resolve("TimeField", "", S::Focused).border != palette.danger);
    }
    constexpr wb::Color kHint{11, 22, 33, 255};
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"TimeField", "", {}, "placeholder"}, {.foreground = kHint});
    TimeFixture f;
    f.ctx.setFontProvider(std::make_unique<wb::MonoTestFont>());
    f.ctx.setTheme(theme);
    f.tf.setTwelveHour(true);
    const auto hinted = [&] {
        f.ctx.update(0);
        int n = 0;
        for (const wb::Vertex& v : f.ctx.paintWindow(f.win).vertices) n += v.color == kHint.packABGR() ? 1 : 0;
        return n;
    };
    CHECK(hinted() == 0);
    f.tf.setTime(std::nullopt);
    CHECK(hinted() == 4 * 7);  // "--", ":", "--" and "AM"
    f.tf.setTime(TimeOfDay{1, 2, 3});
    CHECK(hinted() == 0);
}

TEST_CASE("TimeField: Delete and Backspace empty it, once") {
    for (const wb::Key key : {wb::Key::Delete, wb::Key::Backspace}) {
        TimeFixture f;
        f.tf.setCurrentSegment(1);
        f.key(key, wb::Modifiers{.ctrl = true});
        CHECK(f.changed.empty());
        f.key(key);
        CHECK_FALSE(f.tf.time().has_value());
        CHECK(f.tf.text().empty());
        CHECK(f.changed == Times{std::nullopt});
        CHECK(f.tf.currentSegment() == 0);  // a time typed next starts at its hours
        f.key(key);
        CHECK(f.changed.size() == 1);
        f.type("0930");
        CHECK(f.tf.time() == TimeOfDay{9, 30, 0});
    }
    SUBCASE("unless it must have a time") {
        TimeFixture f;
        f.tf.setClearable(false);
        CHECK_FALSE(f.tf.clearable());
        f.key(wb::Key::Delete);
        f.key(wb::Key::Backspace);
        CHECK(f.tf.time() == TimeOfDay{14, 5, 0});
        CHECK(f.changed.empty());
        f.tf.setTime(std::nullopt);  // the app may
        CHECK_FALSE(f.tf.time().has_value());
        CHECK(f.changed.empty());
    }
    SUBCASE("half-way through a segment") {
        TimeFixture f;
        f.type("1");
        f.key(wb::Key::Backspace);
        f.type("2");  // not 12
        CHECK(f.tf.time() == TimeOfDay{2, 0, 0});
    }
}

TEST_CASE("TimeField: an entry in an empty field starts from the earliest time, else 00:00") {
    TimeFixture f;
    f.tf.setTime(std::nullopt);
    SUBCASE("a digit") {
        f.type("7");
        CHECK(f.changed == Times{TimeOfDay{7, 0, 0}});
    }
    SUBCASE("a digit in the minutes") {
        f.tf.setCurrentSegment(1);
        f.type("7");
        CHECK(f.changed == Times{TimeOfDay{0, 7, 0}});
    }
    SUBCASE("a digit, from the earliest") {
        f.tf.setRange(TimeOfDay{9, 30, 0}, std::nullopt);
        CHECK_FALSE(f.tf.time().has_value());  // a range fills in nothing
        f.type("10");
        CHECK(f.changed == Times{TimeOfDay{10, 30, 0}});
    }
    SUBCASE("steps") {
        f.key(wb::Key::Up);
        CHECK(f.tf.time() == TimeOfDay{1, 0, 0});
        f.tf.setTime(std::nullopt);
        f.key(wb::Key::Down);
        CHECK(f.tf.time() == TimeOfDay{23, 0, 0});
        f.tf.setTime(std::nullopt);
        f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{f.tf.segmentRect(0).center(), {0, 2}});
        f.ctx.update(0);
        CHECK(f.tf.time() == TimeOfDay{2, 0, 0});
    }
    SUBCASE("steps, from the earliest") {
        f.tf.setRange(TimeOfDay{9, 30, 0}, TimeOfDay{17, 15, 0});
        f.key(wb::Key::Up);
        CHECK(f.tf.time() == TimeOfDay{10, 30, 0});
        f.tf.setTime(std::nullopt);
        f.key(wb::Key::Down);  // nothing below it
        CHECK(f.changed == Times{TimeOfDay{10, 30, 0}, TimeOfDay{9, 30, 0}});
    }
    SUBCASE("the letters of a 12-hour clock") {
        f.tf.setTwelveHour(true).setCurrentSegment(2);
        f.type("a");
        CHECK(f.tf.text() == "12:00 AM");
        f.tf.setTime(std::nullopt);
        f.tf.setCurrentSegment(2);
        f.type("p");
        CHECK(f.tf.text() == "12:00 PM");
        f.tf.setTime(std::nullopt);
        f.type("0");  // waits for its second digit, as in a full one
        CHECK(f.tf.text().empty());
        f.type("9");
        CHECK(f.tf.text() == "9:00 AM");
        f.tf.setTime(std::nullopt);
        f.type("12");
        CHECK(f.tf.time() == TimeOfDay{0, 0, 0});
    }
    SUBCASE("the keypad types, its keys do nothing else") {
        for (const wb::Key k : {wb::Key::Keypad5, wb::Key::KeypadDecimal, wb::Key::KeypadAdd, wb::Key::KeypadSubtract})
            f.key(k);
        for (const char* sign : {"+", "-", "/", "*", "."}) f.type(sign);
        CHECK(f.changed.empty());
        f.key(wb::Key::Keypad5);
        f.type("5");
        CHECK(f.changed == Times{TimeOfDay{5, 0, 0}});
    }
    SUBCASE("a touch picks the segment and fills in nothing") {
        const wb::Vec2 p = f.tf.mapToWindow(f.tf.segmentRect(1).center());
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Touch, p});
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Touch, p});
        f.ctx.update(0);
        CHECK(f.tf.currentSegment() == 1);
        CHECK(f.tf.text().empty());
        CHECK(f.changed.empty());
    }
}

TEST_CASE("TimeField: a screen reader steps an empty field and hears a refused time") {
    TimeFixture f;
    f.tf.setTime(std::nullopt).setRange(TimeOfDay{9, 0, 0}, TimeOfDay{17, 30, 0});
    wb::test::RecordingAccessBridge bridge;
    f.ctx.setAccessibilityBridge(&bridge);
    f.ctx.setScreenReaderActive(true);
    const auto frame = [&] {
        f.ctx.update(0);
        f.ctx.render();
    };
    const auto act = [&](wb::AccessAction a) {
        const bool done = f.ctx.requestAccessibilityAction({f.tf.serial(), 0}, a);
        frame();
        return done;
    };
    frame();
    CHECK(act(wb::AccessAction::Increment));
    CHECK(describe(f.tf).value == "10:00");
    CHECK(act(wb::AccessAction::Decrement));
    CHECK(act(wb::AccessAction::Decrement));  // the end: it stays
    CHECK(f.changed == Times{TimeOfDay{10, 0, 0}, TimeOfDay{9, 0, 0}});
    f.type("18");
    const wb::AccessInfo info = describe(f.tf);
    CHECK(info.value == "18:00");
    CHECK(info.states.invalid);
    CHECK(info.description == "Minutes. After the latest time 17:30");
    // Each move to another segment is heard.
    const wb::AccessNodeId id{f.tf.serial(), 0};
    const auto move = [&](wb::Key k) {
        bridge.clear();
        f.key(k);
        frame();
        CHECK(bridge.count(wb::AccessEvent::Kind::NodeChanged, id) == 1);
        return f.ctx.accessibilityTree()->node(id)->info.description;
    };
    CHECK(move(wb::Key::Left) == "Hours. After the latest time 17:30");
    CHECK(move(wb::Key::Right) == "Minutes. After the latest time 17:30");
    // Also with a tooltip and an app's reason; an app's description wins over both.
    f.tf.setTooltip("When it opens");
    CHECK(describe(f.tf).description == "Minutes. After the latest time 17:30");
    f.tf.setInvalidReason("Taken");
    CHECK(describe(f.tf).description == "Minutes. Taken");
    f.tf.setAccessibleDescription("Mine");
    CHECK(describe(f.tf).description == "Mine");
    f.ctx.setAccessibilityBridge(nullptr);
}

TEST_CASE("TimeField: typing 10 into a field from 09:00 shows no error on the way") {
    TimeFixture f;
    f.tf.setRange(TimeOfDay{9, 0, 0}, TimeOfDay{17, 30, 0});
    f.type("1");
    CHECK(f.tf.text() == "01:05");
    CHECK(f.tf.time() == TimeOfDay{14, 5, 0});
    CHECK(f.tf.invalidReason().empty());
    CHECK(f.changed.empty());
    f.type("0");
    CHECK(f.tf.invalidReason().empty());
    CHECK(f.changed == Times{TimeOfDay{10, 5, 0}});
}

TEST_CASE("TimeField: a time outside the range is shown, not committed, and says why") {
    TimeFixture f;
    f.tf.setRange(TimeOfDay{9, 0, 0}, TimeOfDay{17, 30, 0});
    CHECK(f.tf.earliest() == TimeOfDay{9, 0, 0});
    CHECK(f.tf.latest() == TimeOfDay{17, 30, 0});
    const auto refused = [&](const std::string& shown, const std::string& why) {
        CHECK(f.tf.text() == shown);
        CHECK(f.tf.invalidReason() == why);
        CHECK(f.tf.time() == TimeOfDay{14, 5, 0});
        CHECK(f.changed.empty());
    };
    SUBCASE("two digits") {
        f.type("08");
        refused("08:05", "Before the earliest time 09:00");
        // The reason was for that entry, not for the first digit of the next.
        f.tf.setCurrentSegment(0);
        f.type("1");
        refused("01:05", "");
        f.type("1");
        CHECK(f.tf.invalidReason().empty());
        CHECK(f.changed == Times{TimeOfDay{11, 5, 0}});
    }
    SUBCASE("a digit that moves on") {
        f.type("8");
        refused("08:05", "Before the earliest time 09:00");
    }
    SUBCASE("one digit, then Right, Left or Enter") {
        for (const wb::Key k : {wb::Key::Right, wb::Key::Left, wb::Key::Enter}) {
            f.tf.setTime(TimeOfDay{14, 5, 0}).setCurrentSegment(0);
            f.type("1");
            CHECK(f.tf.invalidReason().empty());
            f.key(k);
            refused("01:05", "Before the earliest time 09:00");
        }
    }
    SUBCASE("one digit, then a click on another segment") {
        f.type("1");
        const wb::Vec2 p = f.tf.mapToWindow(f.tf.segmentRect(1).center());
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p});
        f.ctx.update(0);
        refused("01:05", "Before the earliest time 09:00");
    }
    SUBCASE("one digit, then the focus leaves, and the entry stays") {
        f.type("1");
        f.win.clearFocus();
        f.ctx.update(0);
        refused("01:05", "Before the earliest time 09:00");
        f.tf.focus();
        f.ctx.update(0);
        refused("01:05", "Before the earliest time 09:00");
    }
    SUBCASE("after the latest") {
        f.type("1745");
        CHECK(f.tf.text() == "17:45");
        CHECK(f.tf.time() == TimeOfDay{17, 5, 0});  // the hour stands, the minute's "4" does not
        CHECK(f.changed == Times{TimeOfDay{17, 5, 0}, TimeOfDay{17, 4, 0}, TimeOfDay{17, 5, 0}});
        CHECK(f.tf.invalidReason() == "After the latest time 17:30");
    }
    SUBCASE("the time there is typed again") {
        f.type("18");
        refused("18:05", "After the latest time 17:30");
        f.tf.setCurrentSegment(0);
        f.type("14");
        refused("14:05", "");
    }
    SUBCASE("emptied") {
        f.type("08");
        f.key(wb::Key::Delete);
        CHECK(f.tf.invalidReason().empty());
        CHECK(f.changed == Times{std::nullopt});
    }
    SUBCASE("an invalid entry in an empty field") {
        f.tf.setTime(std::nullopt);
        f.type("08");
        CHECK(f.tf.text() == "08:00");
        CHECK_FALSE(f.tf.time().has_value());
        f.key(wb::Key::Delete);
        CHECK(f.tf.text().empty());
        CHECK(f.changed.empty());  // it was empty before
    }
    SUBCASE("setters show the time again") {
        const auto cleared = [&] {
            CHECK(f.tf.invalidReason().empty());
            CHECK(f.tf.time() == TimeOfDay{14, 5, 0});
            CHECK(f.changed.empty());
            f.tf.setCurrentSegment(0);
            f.type("08");
            REQUIRE_FALSE(f.tf.invalidReason().empty());
        };
        f.type("08");
        f.tf.setTime(f.tf.time());
        CHECK(f.tf.text() == "14:05");
        cleared();
        f.tf.setRange(f.tf.earliest(), f.tf.latest());
        CHECK(f.tf.text() == "14:05");
        cleared();
        f.tf.setShowSeconds(true);
        CHECK(f.tf.text() == "14:05:00");
        cleared();
        f.tf.setTwelveHour(true);
        CHECK(f.tf.text() == "2:05:00 PM");
    }
    SUBCASE("the app's own reason stays") {
        f.tf.setInvalidReason("Taken");
        f.type("08");
        CHECK(f.tf.invalidReason() == "Taken");
        f.tf.setCurrentSegment(0);
        f.type("10");
        CHECK(f.tf.invalidReason() == "Taken");
        f.tf.setInvalidReason("");
        f.tf.setCurrentSegment(0);
        f.type("08");
        CHECK(f.tf.invalidReason() == "Before the earliest time 09:00");
    }
}

TEST_CASE("TimeField: a refused entry gives back the time from before its segment") {
    TimeFixture f;
    f.tf.setRange(std::nullopt, TimeOfDay{17, 30, 0});
    const std::string late = "After the latest time 17:30";
    SUBCASE("two digits") {
        f.type("1");
        CHECK(f.tf.time() == TimeOfDay{1, 5, 0});  // as without a range
        f.type("8");
        CHECK(f.tf.text() == "18:05");
        CHECK(f.tf.invalidReason() == late);
        CHECK(f.tf.time() == TimeOfDay{14, 5, 0});
        CHECK(f.changed == Times{TimeOfDay{1, 5, 0}, TimeOfDay{14, 5, 0}});
    }
    SUBCASE("in an empty field") {
        f.tf.setTime(std::nullopt);
        f.type("18");
        CHECK_FALSE(f.tf.time().has_value());
        CHECK(f.changed == Times{TimeOfDay{1, 0, 0}, std::nullopt});
    }
    SUBCASE("a second digit that starts the segment again") {
        f.tf.setRange(TimeOfDay{22, 0, 0}, TimeOfDay{6, 0, 0}).setTime(TimeOfDay{23, 0, 0});
        f.type("27");
        CHECK(f.tf.text() == "07:00");
        CHECK(f.changed == Times{TimeOfDay{2, 0, 0}, TimeOfDay{23, 0, 0}});
    }
    SUBCASE("a later segment can still put it right") {
        f.tf.setTime(TimeOfDay{14, 45, 0});
        f.type("17");
        CHECK(f.tf.text() == "17:45");
        CHECK(f.tf.invalidReason().empty());
        CHECK(f.tf.time() == TimeOfDay{14, 45, 0});
        f.type("20");
        CHECK(f.changed == Times{TimeOfDay{1, 45, 0}, TimeOfDay{14, 45, 0}, TimeOfDay{17, 2, 0}, TimeOfDay{17, 20, 0}});
    }
    SUBCASE("one digit that is left stands") {
        for (const wb::Key k : {wb::Key::Left, wb::Key::Right, wb::Key::Enter}) {
            f.tf.setTime(TimeOfDay{14, 5, 0}).setCurrentSegment(0);
            f.type("1");
            f.key(k);
            CHECK(f.tf.time() == TimeOfDay{1, 5, 0});
        }
        f.tf.setTime(TimeOfDay{14, 5, 0}).setCurrentSegment(0);
        f.type("1");
        f.ctx.update(2.0);
        f.type("18");  // a run of its own
        CHECK(f.tf.time() == TimeOfDay{1, 5, 0});
        f.tf.setTime(TimeOfDay{14, 5, 0}).setCurrentSegment(0);
        f.type("1");
        f.win.clearFocus();
        f.ctx.update(0);
        CHECK(f.tf.time() == TimeOfDay{1, 5, 0});
        CHECK(f.tf.invalidReason().empty());
    }
    SUBCASE("a time or a range the app set meanwhile stands") {
        f.type("1");
        f.tf.setTime(TimeOfDay{10, 0, 0});
        f.type("8");
        CHECK(f.tf.time() == TimeOfDay{10, 0, 0});
        CHECK(f.changed == Times{TimeOfDay{1, 5, 0}});
        f.tf.setTime(TimeOfDay{14, 5, 0}).setCurrentSegment(0);
        f.type("1");
        f.tf.setRange(TimeOfDay{2, 0, 0}, TimeOfDay{17, 30, 0});
        f.type("8");
        CHECK(f.tf.time() == TimeOfDay{2, 0, 0});
        CHECK(f.changed == Times{TimeOfDay{1, 5, 0}, TimeOfDay{1, 5, 0}});
    }
    SUBCASE("a handler of the time given back may destroy the field") {
        bool gone = false;
        f.tf.destroyed.connect([&] { gone = true; });
        f.type("1");
        f.tf.onTimeChanged([&](std::optional<TimeOfDay>) { f.tf.remove(wb::Transition::Immediate); });
        f.type("845");
        f.ctx.update(0);
        CHECK(gone);
        CHECK(f.changed.size() == 2);
    }
}

TEST_CASE("TimeField: writing its own time or range back changes nothing") {
    TimeFixture f;
    f.tf.setRange(std::nullopt, TimeOfDay{17, 30, 0});
    for (const bool back : {false, true}) {
        CAPTURE(back);
        if (back)
            f.tf.onTimeChanged([&](std::optional<TimeOfDay> t) {
                f.tf.setTime(t);
                f.tf.setRange(f.tf.earliest(), f.tf.latest());
            });
        const auto start = [&](std::optional<TimeOfDay> time) {
            f.ctx.update(2.0);
            f.tf.setTime(time).setCurrentSegment(0);
            f.changed.clear();
        };
        start(TimeOfDay{14, 5, 0});
        f.type("18");
        CHECK(f.tf.time() == TimeOfDay{14, 5, 0});
        CHECK(f.tf.text() == "18:05");
        CHECK(f.tf.invalidReason() == "After the latest time 17:30");
        CHECK(f.changed == Times{TimeOfDay{1, 5, 0}, TimeOfDay{14, 5, 0}});
        start(std::nullopt);
        f.type("18");
        CHECK_FALSE(f.tf.time().has_value());
        CHECK(f.tf.text() == "18:00");
        CHECK(f.tf.invalidReason() == "After the latest time 17:30");
        CHECK(f.tf.currentSegment() == 1);
        start(TimeOfDay{14, 5, 0});
        f.type("1745");
        CHECK(f.tf.time() == TimeOfDay{17, 5, 0});
        CHECK(f.tf.text() == "17:45");
        start(TimeOfDay{14, 5, 0});
        f.type("1725");
        CHECK(f.tf.time() == TimeOfDay{17, 25, 0});
        CHECK(f.tf.invalidReason().empty());
    }
    // Not only from a handler.
    f.tf.setTime(TimeOfDay{14, 5, 0}).setCurrentSegment(0);
    f.type("1");
    f.tf.setTime(f.tf.time()).setRange(f.tf.earliest(), f.tf.latest());
    f.type("8");
    CHECK(f.tf.time() == TimeOfDay{14, 5, 0});
    // A refused entry gives way to the time set again.
    f.tf.setTime(f.tf.time());
    CHECK(f.tf.text() == "14:05");
    CHECK(f.tf.invalidReason().empty());
    // Seconds that are hidden: 09:00 stands for 09:00:30.
    f.tf.setRange(TimeOfDay{9, 0, 30}, std::nullopt).setTime(std::nullopt);
    f.type("0900");
    REQUIRE(f.tf.time() == TimeOfDay{9, 0, 30});
    f.type("1");
    CHECK(f.tf.time() == TimeOfDay{9, 1, 0});
    // A digit that waits in an empty field.
    f.tf.setRange(std::nullopt, std::nullopt).setTwelveHour(true).setTime(std::nullopt);
    f.type("0");
    f.tf.setTime(std::nullopt);
    f.type("9");
    CHECK(f.tf.text() == "9:00 AM");
    // Another range that still has the time is no such thing: the time from before may lie outside it.
    f.tf.setTwelveHour(false).setTime(TimeOfDay{23, 5, 0}).setCurrentSegment(0);
    f.type("1");
    f.tf.setRange(std::nullopt, TimeOfDay{17, 30, 0});
    f.type("8");
    CHECK(f.tf.time() == TimeOfDay{1, 5, 0});
}

TEST_CASE("TimeField: setting the time or range there is replaces an entry that is not committed") {
    for (const std::optional<TimeOfDay> time : {std::optional<TimeOfDay>{}, std::optional(TimeOfDay{14, 20, 0})}) {
        for (const bool range : {false, true}) {
            for (const bool open : {false, true}) {
                CAPTURE(time.has_value());
                CAPTURE(range);
                CAPTURE(open);
                TimeFixture f;
                f.tf.setRange(TimeOfDay{9, 30, 0}, TimeOfDay{17, 15, 0}).setTime(time);
                const std::string before = f.tf.text();
                f.type(open ? "17" : "18");  // too late by its minutes, or for good
                REQUIRE(f.tf.text() != before);
                REQUIRE(f.tf.time() == time);
                REQUIRE(f.tf.invalidReason().empty() == open);
                f.changed.clear();
                if (range) f.tf.setRange(f.tf.earliest(), f.tf.latest());
                else f.tf.setTime(time);
                CHECK(f.tf.text() == before);
                CHECK(f.tf.time() == time);
                CHECK(f.tf.invalidReason().empty());
                CHECK(f.tf.currentSegment() == (time ? 1 : 0));  // an emptied field starts at its hours
                CHECK(f.changed.empty());
            }
        }
    }
    // The half is still open.
    TimeFixture f;
    f.tf.setTwelveHour(true).setRange(TimeOfDay{9, 0, 0}, TimeOfDay{17, 0, 0}).setTime(std::nullopt);
    f.type("2");
    REQUIRE(f.tf.text() == "2:00 AM");
    REQUIRE(f.tf.invalidReason().empty());
    f.tf.setTime(std::nullopt);
    CHECK(f.tf.text().empty());
    CHECK(f.tf.currentSegment() == 0);
}

TEST_CASE("TimeField: no reason while a later segment can still bring the time into the range") {
    TimeFixture f;
    // Types a character at a time: the reason after each, "-" for none.
    const auto reasons = [&](const std::string& typed) {
        std::string out;
        for (const char c : typed) {
            f.type(std::string(1, c));
            out += f.tf.invalidReason().empty() ? '-' : '!';
        }
        return out;
    };
    const auto on = [&](std::optional<TimeOfDay> time) {
        f.tf.setTime(time).setCurrentSegment(0);
        f.ctx.update(2.0);
        f.changed.clear();
    };
    SUBCASE("2:00 PM on a 12-hour clock") {
        f.tf.setTwelveHour(true).setRange(TimeOfDay{9, 0, 0}, TimeOfDay{17, 0, 0});
        on(std::nullopt);
        CHECK(reasons("200p") == "----");
        CHECK(f.changed == Times{TimeOfDay{14, 0, 0}});
        on(std::nullopt);
        CHECK(reasons("8") == "!");  // neither 8 AM nor 8 PM
        f.tf.setShowSeconds(true);
        on(std::nullopt);
        CHECK(reasons("20000p") == "------");
        CHECK(f.tf.time() == TimeOfDay{14, 0, 0});
        on(std::nullopt);
        CHECK(reasons("20000a") == "-----!");  // nothing comes after it
        on(std::nullopt);
        CHECK(reasons("50001") == "----!");  // 5:00:01 is too late in the afternoon too
        CHECK_FALSE(f.tf.time().has_value());
    }
    SUBCASE("0930 from 09:30") {
        f.tf.setRange(TimeOfDay{9, 30, 0}, std::nullopt);
        on(TimeOfDay{14, 5, 0});
        CHECK(reasons("0930") == "----");
        CHECK(f.changed == Times{TimeOfDay{9, 30, 0}});
        on(TimeOfDay{14, 5, 0});
        CHECK(reasons("0929") == "---!");
        CHECK(f.tf.time() == TimeOfDay{14, 5, 0});
        f.tf.setRange(TimeOfDay{9, 0, 0}, std::nullopt);
        on(TimeOfDay{14, 5, 0});
        CHECK(reasons("08") == "-!");
    }
    SUBCASE("seconds shown, and a latest time alone") {
        f.tf.setShowSeconds(true).setRange(std::nullopt, TimeOfDay{17, 30, 15});
        on(TimeOfDay{14, 45, 40});
        CHECK(reasons("173010") == "------");
        CHECK(f.tf.time() == TimeOfDay{17, 30, 10});
        on(TimeOfDay{14, 45, 40});
        CHECK(reasons("1731") == "---!");
        on(TimeOfDay{14, 45, 40});
        CHECK(reasons("173016") == "-----!");
        CHECK(f.tf.time() == TimeOfDay{14, 45, 40});
    }
    SUBCASE("seconds hidden") {
        f.tf.setRange(TimeOfDay{9, 30, 30}, TimeOfDay{17, 30, 15});
        on(TimeOfDay{14, 45, 40});
        CHECK(reasons("0930") == "----");
        CHECK(f.tf.time() == TimeOfDay{9, 30, 40});
        on(TimeOfDay{14, 45, 40});
        CHECK(reasons("1730") == "----");
        CHECK(f.tf.time() == TimeOfDay{17, 30, 15});
    }
    SUBCASE("midnight on a 12-hour clock") {
        f.tf.setTwelveHour(true).setRange(TimeOfDay{22, 0, 0}, TimeOfDay{6, 0, 0});
        on(TimeOfDay{23, 15, 0});
        CHECK(reasons("1230a") == "-----");
        CHECK(f.tf.time() == TimeOfDay{0, 30, 0});
        on(std::nullopt);
        CHECK(reasons("1230p") == "----!");
        CHECK_FALSE(f.tf.time().has_value());
    }
    SUBCASE("over midnight on a 24-hour clock") {
        f.tf.setRange(TimeOfDay{22, 30, 0}, TimeOfDay{6, 15, 0});
        on(TimeOfDay{23, 20, 0});
        CHECK(reasons("0610") == "----");
        on(TimeOfDay{23, 20, 0});
        CHECK(reasons("2245") == "----");
        on(TimeOfDay{23, 20, 0});
        CHECK(reasons("07") == "-!");
    }
    SUBCASE("Right asks the same, Left, Enter and leaving the field do not wait") {
        f.tf.setTwelveHour(true).setRange(TimeOfDay{9, 0, 0}, TimeOfDay{17, 0, 0});
        const auto open = [&] {
            on(std::nullopt);
            f.type("2");
            REQUIRE(f.tf.text() == "2:00 AM");
            REQUIRE(f.tf.currentSegment() == 1);
            CHECK(f.tf.invalidReason().empty());
        };
        open();
        f.key(wb::Key::Right);
        CHECK(f.tf.currentSegment() == 2);
        CHECK(f.tf.invalidReason().empty());
        f.key(wb::Key::Right);  // nothing after AM/PM
        CHECK_FALSE(f.tf.invalidReason().empty());
        for (const wb::Key k : {wb::Key::Left, wb::Key::Enter}) {
            open();
            f.key(k);
            CHECK(f.tf.invalidReason() == "Before the earliest time 9:00 AM");
        }
        open();
        f.key(wb::Key::Down);  // a step away from the range
        CHECK(f.tf.invalidReason() == "Before the earliest time 9:00 AM");
        open();
        f.win.clearFocus();
        f.ctx.update(0);
        CHECK(f.tf.invalidReason() == "Before the earliest time 9:00 AM");
    }
}

TEST_CASE("TimeField: a first digit keeps no reason of another entry") {
    TimeFixture f;
    f.tf.setRange(TimeOfDay{9, 0, 0}, TimeOfDay{17, 30, 0});
    f.type("18");
    REQUIRE(f.tf.invalidReason() == "After the latest time 17:30");
    f.type("2");  // 18:02: no minute will do
    CHECK(f.tf.text() == "18:02");
    CHECK(f.tf.invalidReason() == "After the latest time 17:30");
    f.tf.setCurrentSegment(0);
    f.type("0");  // 09 would do
    CHECK(f.tf.text() == "00:02");
    CHECK(f.tf.invalidReason().empty());
    // Refused for good, it has its own reason.
    f.tf.setRange(TimeOfDay{11, 0, 0}, TimeOfDay{17, 30, 0}).setCurrentSegment(0);
    f.type("18");
    f.tf.setCurrentSegment(0);
    f.type("0");
    CHECK(f.tf.invalidReason() == "Before the earliest time 11:00");
}

TEST_CASE("TimeField: Backspace drops a digit that waits in an empty field") {
    TimeFixture f;
    f.tf.setTwelveHour(true).setTime(std::nullopt);
    f.type("0");
    f.key(wb::Key::Backspace);
    f.type("12");
    CHECK(f.tf.text() == "12:00 AM");
    CHECK(f.tf.currentSegment() == 1);
}

TEST_CASE("TimeField: equal ends allow one time") {
    TimeFixture f;
    f.tf.setRange(TimeOfDay{9, 0, 0}, TimeOfDay{9, 0, 0});
    CHECK(f.tf.time() == TimeOfDay{9, 0, 0});
    f.key(wb::Key::Up);
    f.key(wb::Key::Down);
    CHECK(f.changed.empty());
    f.type("10");
    CHECK(f.tf.time() == TimeOfDay{9, 0, 0});
    CHECK(f.tf.invalidReason() == "After the latest time 09:00");
}

TEST_CASE("TimeField: setTime and setRange move a time into the range, silently") {
    TimeFixture f;
    f.tf.setRange(TimeOfDay{9, 0, 0}, TimeOfDay{12, 0, 0});
    CHECK(f.tf.time() == TimeOfDay{12, 0, 0});  // the present time was outside
    CHECK(f.tf.text() == "12:00");
    f.tf.setTime(TimeOfDay{3, 0, 0});
    CHECK(f.tf.time() == TimeOfDay{9, 0, 0});
    f.tf.setTime(TimeOfDay{23, 59, 0});  // not over midnight to 09:00
    CHECK(f.tf.time() == TimeOfDay{12, 0, 0});
    f.tf.setRange(TimeOfDay{22, 0, 0}, TimeOfDay{6, 0, 0});
    CHECK(f.tf.time() == TimeOfDay{6, 0, 0});
    f.tf.setTime(TimeOfDay{20, 0, 0});
    CHECK(f.tf.time() == TimeOfDay{22, 0, 0});
    f.tf.setTime(TimeOfDay{14, 0, 0});  // half-way: the earliest
    CHECK(f.tf.time() == TimeOfDay{22, 0, 0});
    for (const TimeOfDay in : {TimeOfDay{22, 0, 0}, TimeOfDay{0, 0, 0}, TimeOfDay{6, 0, 0}}) {
        f.tf.setTime(in);
        CHECK(f.tf.time() == in);
    }
    f.tf.setRange(TimeOfDay{24, 0, 0}, TimeOfDay{5, 60, 0});  // invalid ends: none
    CHECK_FALSE(f.tf.earliest().has_value());
    CHECK_FALSE(f.tf.latest().has_value());
    // Half-way through a segment: the digit's run goes on.
    f.tf.setTime(TimeOfDay{14, 5, 0});
    f.type("1");
    const std::size_t n = f.changed.size();
    f.tf.setRange(TimeOfDay{9, 0, 0}, std::nullopt);
    CHECK(f.tf.time() == TimeOfDay{9, 0, 0});
    CHECK(f.changed.size() == n);
    f.type("0");
    CHECK(f.tf.time() == TimeOfDay{10, 0, 0});
    f.tf.setTime(std::nullopt);
    f.tf.setRange(TimeOfDay{1, 0, 0}, TimeOfDay{2, 0, 0});
    CHECK_FALSE(f.tf.time().has_value());
}

TEST_CASE("TimeField: a step stops at the range's end") {
    TimeFixture f;
    const auto steps = [&](TimeOfDay from, int segment, wb::Key k) {
        f.tf.setTime(from);
        REQUIRE(f.tf.time() == from);
        f.tf.setCurrentSegment(segment);
        f.key(k);
        CHECK(f.tf.invalidReason().empty());
        return f.tf.time().value_or(TimeOfDay{});
    };
    constexpr wb::Key kUp = wb::Key::Up, kDown = wb::Key::Down;
    SUBCASE("parts of an hour") {
        f.tf.setRange(TimeOfDay{9, 30, 0}, TimeOfDay{17, 15, 0});
        CHECK(steps({10, 0, 0}, 0, kDown) == TimeOfDay{9, 30, 0});
        CHECK(steps({10, 45, 0}, 0, kDown) == TimeOfDay{9, 45, 0});
        CHECK(steps({9, 45, 0}, 0, kDown) == TimeOfDay{9, 45, 0});
        CHECK(steps({16, 30, 0}, 0, kUp) == TimeOfDay{17, 15, 0});
        CHECK(steps({16, 10, 0}, 0, kUp) == TimeOfDay{17, 10, 0});
        CHECK(steps({17, 0, 0}, 0, kUp) == TimeOfDay{17, 0, 0});
        CHECK(steps({9, 30, 0}, 1, kDown) == TimeOfDay{9, 30, 0});
        CHECK(steps({9, 59, 0}, 1, kUp) == TimeOfDay{9, 59, 0});
        CHECK(steps({17, 15, 0}, 1, kUp) == TimeOfDay{17, 15, 0});
        CHECK(steps({17, 0, 0}, 1, kDown) == TimeOfDay{17, 0, 0});
        CHECK(steps({12, 59, 0}, 1, kUp) == TimeOfDay{12, 0, 0});  // no end in this hour: as ever
        CHECK(steps({12, 0, 0}, 1, kDown) == TimeOfDay{12, 59, 0});
        // A fast wheel stops there too.
        f.tf.setTime(TimeOfDay{11, 0, 0}).setCurrentSegment(0);
        f.changed.clear();
        f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{f.tf.segmentRect(0).center(), {0, -500}});
        f.ctx.update(0);
        CHECK(f.changed == Times{TimeOfDay{9, 30, 0}});
    }
    SUBCASE("the day's last and first minute") {
        f.tf.setRange(TimeOfDay{0, 0, 0}, TimeOfDay{23, 59, 0});
        CHECK(steps({23, 30, 0}, 0, kUp) == TimeOfDay{23, 30, 0});
        CHECK(steps({0, 30, 0}, 0, kDown) == TimeOfDay{0, 30, 0});
        f.tf.setRange(TimeOfDay{9, 0, 0}, std::nullopt);
        CHECK(steps({23, 30, 0}, 0, kUp) == TimeOfDay{23, 30, 0});
    }
    SUBCASE("over midnight") {
        f.tf.setRange(TimeOfDay{22, 30, 0}, TimeOfDay{6, 15, 0});
        CHECK(steps({23, 0, 0}, 0, kUp) == TimeOfDay{0, 0, 0});
        CHECK(steps({0, 0, 0}, 0, kDown) == TimeOfDay{23, 0, 0});
        CHECK(steps({23, 0, 0}, 0, kDown) == TimeOfDay{22, 30, 0});
        CHECK(steps({22, 30, 0}, 0, kDown) == TimeOfDay{22, 30, 0});
        CHECK(steps({5, 30, 0}, 0, kUp) == TimeOfDay{6, 15, 0});
        CHECK(steps({6, 0, 0}, 0, kUp) == TimeOfDay{6, 0, 0});
        CHECK(steps({6, 15, 0}, 1, kUp) == TimeOfDay{6, 15, 0});
        CHECK(steps({22, 30, 0}, 1, kDown) == TimeOfDay{22, 30, 0});
    }
    SUBCASE("a 12-hour clock") {
        f.tf.setTwelveHour(true);
        f.tf.setRange(TimeOfDay{9, 0, 0}, TimeOfDay{17, 0, 0});
        CHECK(steps({11, 0, 0}, 0, kUp) == TimeOfDay{11, 0, 0});  // the hour keeps its half
        CHECK(steps({12, 0, 0}, 0, kUp) == TimeOfDay{13, 0, 0});
        CHECK(steps({12, 0, 0}, 0, kDown) == TimeOfDay{12, 0, 0});
        CHECK(steps({10, 0, 0}, 2, kUp) == TimeOfDay{17, 0, 0});  // 10 PM is too late
        CHECK(steps({15, 0, 0}, 2, kUp) == TimeOfDay{9, 0, 0});
        CHECK(steps({10, 0, 0}, 2, kDown) == TimeOfDay{17, 0, 0});
        f.tf.setRange(TimeOfDay{9, 0, 0}, TimeOfDay{11, 30, 0});
        CHECK(steps({10, 0, 0}, 2, kUp) == TimeOfDay{10, 0, 0});
        f.tf.setRange(TimeOfDay{22, 0, 0}, TimeOfDay{6, 0, 0});
        CHECK(steps({23, 0, 0}, 0, kUp) == TimeOfDay{23, 0, 0});
        CHECK(steps({0, 0, 0}, 0, kUp) == TimeOfDay{1, 0, 0});
        CHECK(steps({23, 0, 0}, 2, kUp) == TimeOfDay{6, 0, 0});
        CHECK(steps({0, 30, 0}, 2, kUp) == TimeOfDay{22, 0, 0});
    }
    SUBCASE("seconds") {
        f.tf.setShowSeconds(true);
        f.tf.setRange(TimeOfDay{9, 0, 30}, TimeOfDay{17, 30, 15});
        CHECK(steps({9, 0, 30}, 2, kDown) == TimeOfDay{9, 0, 30});
        CHECK(steps({9, 1, 0}, 1, kDown) == TimeOfDay{9, 0, 30});
        CHECK(steps({17, 29, 59}, 1, kUp) == TimeOfDay{17, 30, 15});
        CHECK(steps({12, 0, 59}, 2, kUp) == TimeOfDay{12, 0, 0});
    }
}

TEST_CASE("TimeField: a step from outside the range goes towards it") {
    TimeFixture f;
    const auto steps = [&](const std::string& typed, int segment, wb::Key k) {
        f.tf.setTime(std::nullopt);
        CHECK(f.tf.text().empty());
        f.ctx.update(2.0);
        f.type(typed);
        REQUIRE_FALSE(f.tf.invalidReason().empty());
        f.tf.setCurrentSegment(segment);
        f.key(k);
        return f.tf.text() + (f.tf.invalidReason().empty() ? "" : "!");
    };
    constexpr wb::Key kUp = wb::Key::Up, kDown = wb::Key::Down;
    f.tf.setRange(TimeOfDay{9, 30, 0}, TimeOfDay{17, 15, 0});
    CHECK(steps("0300", 0, kUp) == "09:30");
    CHECK(steps("0300", 0, kDown) == "03:00!");
    CHECK(steps("2000", 0, kDown) == "17:00");
    CHECK(steps("2000", 0, kUp) == "20:00!");
    CHECK(steps("0910", 1, kUp) == "09:30");
    CHECK(steps("0710", 1, kUp) == "09:30");  // no minute of 07 will do
    CHECK(steps("2010", 1, kDown) == "17:15");
    f.tf.setRange(TimeOfDay{22, 0, 0}, TimeOfDay{6, 0, 0});
    CHECK(steps("1200", 0, kUp) == "22:00");
    CHECK(steps("1200", 0, kDown) == "06:00");
    CHECK(steps("1230", 1, kUp) == "22:00");
    f.tf.setTwelveHour(true);
    CHECK(steps("1100a", 0, kUp) == "10:00 PM");  // no later hour of the morning will do
    CHECK(steps("0100p", 0, kDown) == "6:00 AM");
    CHECK(steps("1100a", 2, kUp) == "11:00 PM");
    CHECK(steps("1100a", 2, kDown) == "11:00 PM");
}

TEST_CASE("TimeField: ranges over midnight, with both clocks") {
    TimeFixture f;
    f.tf.setTime(std::nullopt);
    f.tf.setRange(TimeOfDay{22, 0, 0}, TimeOfDay{6, 0, 0});
    for (const auto& [typed, time] : {std::pair{"2200", TimeOfDay{22, 0, 0}}, std::pair{"2359", TimeOfDay{23, 59, 0}},
                                      std::pair{"0000", TimeOfDay{0, 0, 0}}, std::pair{"0600", TimeOfDay{6, 0, 0}}}) {
        CAPTURE(typed);
        f.tf.setTime(std::nullopt);
        f.type(typed);
        CHECK(f.tf.time() == time);
        CHECK(f.tf.invalidReason().empty());
    }
    for (const auto& [typed, shown] : {std::pair{"2159", "21:59"}, std::pair{"0601", "06:01"}, std::pair{"1200", "12:00"}}) {
        CAPTURE(typed);
        f.tf.setTime(std::nullopt);
        CHECK(f.tf.text().empty());
        f.type(typed);
        CHECK(f.tf.text() == shown);
        CHECK(f.tf.invalidReason() == "Not between 22:00 and 06:00");
    }
    f.tf.setTwelveHour(true);
    f.tf.setTime(TimeOfDay{23, 0, 0}).setCurrentSegment(0);
    f.type("12");  // 12 PM is noon
    CHECK(f.tf.text() == "12:00 PM");
    CHECK(f.tf.time() == TimeOfDay{23, 0, 0});
    CHECK(f.tf.invalidReason().empty());  // AM would do
    f.tf.setCurrentSegment(2);
    CHECK(f.tf.invalidReason().empty());
    f.type("a");  // and 12 AM midnight
    CHECK(f.tf.time() == TimeOfDay{0, 0, 0});
    CHECK(f.tf.invalidReason().empty());
    f.tf.setTime(TimeOfDay{5, 0, 0}).setCurrentSegment(2);
    f.type("p");
    CHECK(f.tf.text() == "5:00 PM");
    CHECK(f.tf.invalidReason() == "Not between 10:00 PM and 6:00 AM");
    f.tf.setAmPmNames("am", "pm");  // the reason follows the field's names
    CHECK(f.tf.invalidReason() == "Not between 10:00 pm and 6:00 am");
}

TEST_CASE("TimeField: the range's seconds count while they are hidden") {
    TimeFixture f;
    f.tf.setTime(std::nullopt);
    f.tf.setRange(TimeOfDay{9, 0, 30}, TimeOfDay{17, 30, 15});
    f.type("1730");
    CHECK(f.tf.time() == TimeOfDay{17, 30, 0});
    CHECK(f.tf.invalidReason().empty());
    f.tf.setTime(std::nullopt);
    f.type("0900");
    CHECK(f.tf.time() == TimeOfDay{9, 0, 30});  // the first second of it that is allowed
    f.ctx.update(2.0);
    f.type("15");
    CHECK(f.tf.time() == TimeOfDay{9, 15, 0});  // which goes no further
    f.ctx.update(2.0);
    f.type("00");
    f.key(wb::Key::Down);
    CHECK(f.tf.time() == TimeOfDay{9, 0, 30});
    // Seconds the app set are kept where they can be.
    f.tf.setTime(TimeOfDay{12, 30, 40}).setCurrentSegment(0);
    f.type("17");
    CHECK(f.tf.time() == TimeOfDay{17, 30, 15});
    CHECK(f.tf.text() == "17:30");
    f.tf.setShowSeconds(true);
    CHECK(f.tf.text() == "17:30:15");
    f.ctx.update(2.0);
    f.tf.setCurrentSegment(2);
    f.type("16");
    CHECK(f.tf.time() == TimeOfDay{17, 30, 15});
    CHECK(f.tf.invalidReason() == "After the latest time 17:30:15");
}

TEST_CASE("TimeField: a timeChanged slot may change the field") {
    TimeFixture f;
    SUBCASE("its value") {
        f.tf.onTimeChanged([&](std::optional<TimeOfDay> t) {
            if (t) f.tf.setTime(TimeOfDay{t->hour, 30, 0});
        });
        f.type("10");
        CHECK(f.tf.time() == TimeOfDay{10, 30, 0});
        CHECK(f.changed == Times{TimeOfDay{1, 5, 0}, TimeOfDay{10, 30, 0}});
    }
    SUBCASE("to nothing") {
        f.tf.onTimeChanged([&](std::optional<TimeOfDay>) { f.tf.setTime(std::nullopt); });
        f.type("10");  // each digit starts anew
        CHECK_FALSE(f.tf.time().has_value());
        CHECK(f.changed == Times{TimeOfDay{1, 5, 0}, TimeOfDay{0, 0, 0}});
    }
    SUBCASE("its range") {
        f.tf.onTimeChanged([&](std::optional<TimeOfDay>) { f.tf.setRange(TimeOfDay{20, 0, 0}, std::nullopt); });
        f.key(wb::Key::Up);
        CHECK(f.tf.time() == TimeOfDay{20, 0, 0});
        CHECK(f.changed == Times{TimeOfDay{15, 5, 0}});
    }
    SUBCASE("destroyed as it is emptied, and by typing in an empty one") {
        bool gone = false;
        f.tf.destroyed.connect([&] { gone = true; });
        SUBCASE("") { f.tf.setTime(TimeOfDay{8, 0, 0}); }
        SUBCASE("") { f.tf.setTime(std::nullopt); }
        const bool empty = !f.tf.time();
        f.tf.onTimeChanged([&](std::optional<TimeOfDay>) { f.tf.remove(wb::Transition::Immediate); });
        if (empty) f.type("1234");
        else f.key(wb::Key::Delete);
        f.ctx.update(0);
        CHECK(gone);
        CHECK(f.changed.size() == 1);
    }
}

// --- Accessibility -------------------------------------------------------------------------------

TEST_CASE("DateField and TimeField: accessibility names, values and actions") {
    wb::test::RecordingAccessBridge bridge;  // outlives the context
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{500, 500}});
    wb::Column& col = win.root().add<wb::Column>();
    auto& df = col.add<wb::DateField>(Date{2026, 12, 22});
    auto& tf = col.add<wb::TimeField>(TimeOfDay{0, 30, 0});
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    const auto frame = [&] {
        ctx.update(0);
        ctx.render();
    };
    frame();
    frame();
    const auto act = [&](const wb::Widget& w, wb::AccessAction a) {
        if (!ctx.requestAccessibilityAction({w.serial(), 0}, a)) return false;
        frame();
        frame();
        return true;
    };

    wb::AccessInfo field = describe(df.textField());
    CHECK(field.role == wb::AccessRole::TextField);
    CHECK(field.name == "Date");
    CHECK(field.value == "2026-12-22");
    wb::AccessInfo button = describe(df.button());
    CHECK(button.role == wb::AccessRole::Button);
    CHECK(button.name == "Choose date");
    CHECK(describe(df).role == wb::AccessRole::Group);
    df.setLabel("Due");
    CHECK(describe(df).name == "Due");
    CHECK(describe(df.textField()).name == "Due");
    CHECK(field.states.expandable);
    CHECK_FALSE(field.states.expanded);
    CHECK(field.actions.has(wb::AccessAction::Expand));
    CHECK(act(df.textField(), wb::AccessAction::Expand));
    CHECK(df.isOpen());
    field = describe(df.textField());
    CHECK(field.states.expanded);
    CHECK(field.actions.has(wb::AccessAction::Collapse));
    CHECK(act(df.textField(), wb::AccessAction::Collapse));
    CHECK_FALSE(df.isOpen());
    // The button's Activate opens the popup, whose Calendar is named.
    CHECK(act(df.button(), wb::AccessAction::Activate));
    CHECK(df.isOpen());
    REQUIRE(df.calendar() != nullptr);
    CHECK(describe(*df.calendar()).name == "Calendar");
    df.close();
    frame();

    tf.setTwelveHour(true);
    wb::AccessInfo time = describe(tf);
    CHECK(time.role == wb::AccessRole::SpinButton);
    CHECK(time.name == "Time");
    CHECK(time.value == "12:30 AM");
    CHECK(time.description == "Hours");
    CHECK(time.actions.has(wb::AccessAction::Increment));
    CHECK(time.actions.has(wb::AccessAction::Decrement));
    Times changed;
    tf.onTimeChanged([&](std::optional<TimeOfDay> t) { changed.push_back(t); });
    tf.setCurrentSegment(1);
    CHECK(describe(tf).description == "Minutes");
    CHECK(act(tf, wb::AccessAction::Increment));
    CHECK(tf.time() == TimeOfDay{0, 31, 0});
    CHECK(act(tf, wb::AccessAction::Decrement));
    CHECK(tf.time() == TimeOfDay{0, 30, 0});
    CHECK(changed.size() == 2);
    tf.setCurrentSegment(2);
    CHECK(describe(tf).description == "AM/PM");
    tf.setLabel("Alarm");
    CHECK(describe(tf).name == "Alarm");
}

TEST_CASE("DateField: the text field is read with the DateField's name") {
    wb::test::RecordingAccessBridge bridge;  // outlives the context
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{500, 500}});
    wb::Column& col = win.root().add<wb::Column>();
    auto& title = col.add<wb::Label>("Due date");
    auto& df = col.add<wb::DateField>(Date{2026, 12, 22});
    wb::TextField& text = df.textField();
    const auto name = [&] { return describe(text).name; };
    REQUIRE(name() == "Date");
    CHECK(text.textDirection() == wb::TextDirection::LeftToRight);

    SUBCASE("a label link") {
        df.setLabeledBy(&title);
        CHECK(describe(df).name == "Due date");
        CHECK(name() == "Due date");
        // The link is the DateField's: the relation is told of it alone.
        CHECK(describe(df).labeledBy == wb::AccessNodeId{title.serial(), 0});
        CHECK_FALSE(describe(text).labeledBy.has_value());
        df.setLabel("Own label");
        CHECK(name() == "Due date");
        title.setText("");  // names nothing
        CHECK(name() == "Own label");
        title.setText("Due date");
        df.setLabeledBy(nullptr);
        CHECK(name() == "Own label");
    }
    SUBCASE("setAccessibleName, which wins over the link and the label") {
        df.setLabel("Own label");
        df.setLabeledBy(&title);
        df.setAccessibleName("Deadline");
        CHECK(name() == "Deadline");
        df.setAccessibleName("");
        CHECK(name() == "Due date");
    }
    SUBCASE("setLabel") {
        df.setLabel("Due");
        CHECK(name() == "Due");
        df.setLabel("");
        CHECK(name() == "Date");
    }
    SUBCASE("a placeholder names it only when the DateField has no name") {
        text.setPlaceholder("Any day");
        CHECK(name() == "Any day");
        df.setLabeledBy(&title);
        CHECK(name() == "Due date");
    }
    SUBCASE("the text field's own name wins") {
        auto& other = col.add<wb::Label>("Other");
        df.setLabeledBy(&title);
        text.setLabel("Mine");
        CHECK(name() == "Mine");
        text.setLabeledBy(&other);
        CHECK(name() == "Other");
        CHECK(describe(text).labeledBy == wb::AccessNodeId{other.serial(), 0});
        text.setAccessibleName("App's");
        CHECK(name() == "App's");
    }
    SUBCASE("a label that reads the text field in turn") {
        auto& unnamed = col.add<wb::TextField>();
        df.setLabeledBy(&unnamed);
        unnamed.setLabeledBy(&text);
        CHECK(name() == "Date");
        CHECK(describe(unnamed).name == "Date");
    }
    SUBCASE("a reader hears a changed name") {
        df.setLabeledBy(&title);
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        const wb::AccessNodeId id{text.serial(), 0};
        const auto frame = [&] {
            ctx.update(0);
            ctx.render();
        };
        frame();
        frame();
        bridge.clear();
        REQUIRE(ctx.accessibilityTree()->node(id)->info.name == "Due date");
        title.setText("Deadline");
        frame();
        CHECK(ctx.accessibilityTree()->node(id)->info.name == "Deadline");
        CHECK(bridge.count(wb::AccessEvent::Kind::NodeChanged, id) == 1);
        df.setAccessibleName("Last day");  // repaints nothing
        frame();
        CHECK(ctx.accessibilityTree()->node(id)->info.name == "Last day");
        CHECK(bridge.count(wb::AccessEvent::Kind::NodeChanged, id) == 2);
        ctx.setAccessibilityBridge(nullptr);
    }
    SUBCASE("a test driver finds the text field by the label") {
        df.setLabeledBy(&title);
        wb::TestDriver ui(win);
        const wb::TestTarget found = ui.find("Due date");
        CHECK(found.widget() == &text);
        ui.click(found);
        CHECK(text.hasFocus());
        ui.key(wb::Key::Down);
        CHECK(df.isOpen());
    }
}

namespace {

// DateFields whose description asks for that of a widget of their own, which is named after them.
struct FieldReader : wb::DateField {
    using DateField::DateField;
    bool fails = false;
    std::string own;  // a name it gives itself
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        DateField::describeAccessibility(out);
        if (fails) throw std::runtime_error("no description");
        out.value = describe(textField()).value;
        if (!own.empty()) out.name = own;
    }
};
struct PopupReader : wb::DateField {
    using DateField::DateField;
    const wb::Popup* popup() const {
        const wb::Widget* w = calendar();
        while (w && !dynamic_cast<const wb::Popup*>(w)) w = w->parent();
        return static_cast<const wb::Popup*>(w);
    }
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        DateField::describeAccessibility(out);
        if (const wb::Popup* p = popup()) out.value = describe(*p).name;
    }
};

}  // namespace

TEST_CASE("DateField: a subclass may read its text field or popup to describe itself") {
    wb::Context ctx;
    wb::Column& col = ctx.createWindow({.size{500, 500}}).root().add<wb::Column>();
    auto& title = col.add<wb::Label>("Due date");
    SUBCASE("the text field") {
        auto& df = col.add<FieldReader>(Date{2026, 12, 22});
        CHECK(describe(df.textField()).name == "Date");
        CHECK(describe(df).value == "2026-12-22");
        df.setLabel("Due");
        CHECK(describe(df.textField()).name == "Due");
        CHECK(describe(df).value == "2026-12-22");
        df.setLabeledBy(&title);
        CHECK(describe(df.textField()).name == "Due date");
        CHECK(describe(df).name == "Due date");
        CHECK(describe(df).value == "2026-12-22");
    }
    SUBCASE("the text field, and names itself") {
        auto& df = col.add<FieldReader>(Date{2026, 12, 22});
        df.own = "Deadline";
        CHECK(describe(df.textField()).name == "Deadline");
        df.fails = true;  // it leaves nothing behind
        CHECK_THROWS_AS(describe(df.textField()), std::runtime_error);
        df.fails = false;
        CHECK(describe(df.textField()).name == "Deadline");
    }
    SUBCASE("the popup, which is named after the text field") {
        auto& df = col.add<PopupReader>(Date{2026, 12, 22});
        ctx.update(0);
        df.open();
        ctx.update(0);
        REQUIRE(df.popup() != nullptr);
        CHECK(describe(df.textField()).name == "Date");
        CHECK(describe(*df.popup()).name == "Date");
        CHECK(describe(df).value == "Date");
        df.setLabeledBy(&title);
        CHECK(describe(df.textField()).name == "Due date");
        CHECK(describe(df).value == "Due date");
    }
}

TEST_CASE("DateField: removed by its text field's committed, it emits no dateChanged") {
    for (const bool enter : {false, true}) {
        CAPTURE(enter);
        DateFixture f;
        bool gone = false;
        int commits = 0;
        f.df.destroyed.connect([&] { gone = true; });
        f.df.textField().onCommit([&](const std::string&) {
            ++commits;
            f.df.remove();
        });
        f.retype("2026-03-04");
        if (enter) {
            f.key(wb::Key::Enter);
        } else {
            f.other.focus();
            f.ctx.update(0);
        }
        f.ctx.update(0);
        CHECK(gone);
        CHECK(commits == 1);
        CHECK(f.changed.empty());
    }
}

TEST_CASE("DateField: a screen reader's SetText on its text field commits the date, once") {
    for (const bool focused : {false, true})
        for (const bool tidies : {false, true}) {
            CAPTURE(focused);
            CAPTURE(tidies);
            DateFixture f;
            wb::TextField& t = f.df.textField();
            if (!focused) f.other.focus();
            f.ctx.update(0);
            if (tidies) t.onCommit([&t](const std::string& s) { t.setText(s + "-04"); });
            REQUIRE(wb::test::readerSetsText(f.ctx, t, tidies ? "2026-03" : "2026-03-04"));
            CHECK(f.changed == std::vector<std::optional<Date>>{Date{2026, 3, 4}});
            f.ctx.update(0);
            t.focus();
            f.key(wb::Key::Enter);
            f.key(wb::Key::Escape);
            f.other.focus();
            f.ctx.update(0);
            CHECK(f.changed.size() == 1);
            CHECK(t.text() == "2026-03-04");
            CHECK(t.invalidReason().empty());
        }
}

TEST_CASE("DateField: a screen reader's text that is no date gives the reason and keeps the date") {
    for (const bool focused : {false, true}) {
        CAPTURE(focused);
        DateFixture f;
        wb::TextField& t = f.df.textField();
        if (!focused) f.other.focus();
        f.ctx.update(0);
        REQUIRE(wb::test::readerSetsText(f.ctx, t, "2026-13"));
        f.ctx.update(0);
        CHECK_FALSE(t.invalidReason().empty());
        CHECK(t.text() == "2026-13");
        CHECK(f.changed.empty());
        CHECK(f.df.date() == Date{2026, 12, 22});
    }
}

TEST_CASE("DateField: text dragged out of its text field without the focus commits") {
    DateFixture f;
    auto& target = f.col.add<wb::Panel>();
    target.layout().preferred = wb::Size{200, 40};
    wb::TextField& t = f.df.textField();
    // The focus goes while the drag runs, so the blur is paid before the text is deleted.
    target.setDropHandler({.over =
                               [&f](const wb::DragEvent&) {
                                   f.win.clearFocus();
                                   return wb::DropAction::Move;
                               },
                           .drop = [](const wb::DragEvent&, wb::DropAction) { return true; }});
    t.selectAll();
    f.ctx.update(0);
    const auto ptr = [&f](wb::PointerAction a, wb::Vec2 p) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p});
        f.ctx.update(0);
    };
    const wb::Vec2 from{t.bounds().x + 30, t.bounds().center().y}, to = target.bounds().center();
    ptr(wb::PointerAction::Down, from);
    ptr(wb::PointerAction::Move, {from.x + 30, from.y});
    ptr(wb::PointerAction::Move, to);
    ptr(wb::PointerAction::Up, to);
    f.ctx.update(0);
    CHECK(t.text().empty());
    CHECK(f.changed == std::vector<std::optional<Date>>{std::nullopt});
}

TEST_CASE("DateField: removed by a handler of a SetText") {
    for (const bool byDate : {false, true}) {
        CAPTURE(byDate);
        DateFixture f;
        bool gone = false;
        f.df.destroyed.connect([&gone] { gone = true; });
        if (byDate) f.df.onDateChanged([&f](std::optional<Date>) { f.df.remove(); });
        else f.df.textField().onCommit([&f](const std::string&) { f.df.remove(); });
        REQUIRE(wb::test::readerSetsText(f.ctx, f.df.textField(), "2026-03-04"));
        f.ctx.update(0);
        CHECK(gone);
        CHECK(f.changed.size() == (byDate ? 1u : 0u));
    }
}

TEST_CASE("DateField: removed by a handler of an Enter that a host sends itself") {
    for (const bool byDate : {false, true}) {
        CAPTURE(byDate);
        DateFixture f;
        bool gone = false;
        f.df.destroyed.connect([&gone] { gone = true; });
        wb::TextField& t = f.df.textField();
        if (byDate) f.df.onDateChanged([&f](std::optional<Date>) { f.df.remove(); });
        else t.onCommit([&f](const std::string&) { f.df.remove(); });
        t.focus();
        t.selectAll();
        f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"2026-03-04"});
        f.ctx.update(0);
        t.handleEvent(wb::KeyEvent{wb::Key::Enter, true, false, {}});
        CHECK(gone);
        CHECK(f.changed.size() == (byDate ? 1u : 0u));
    }
}
