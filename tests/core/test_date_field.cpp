#include <doctest/doctest.h>

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/calendar.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/date_field.hpp"
#include "widgetbox/date_time.hpp"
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
    std::vector<TimeOfDay> changed;

    TimeFixture() {
        tf.onTimeChanged([this](TimeOfDay t) { changed.push_back(t); });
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
    CHECK(f.tf.text() == f.tf.time().format("h:mm A"));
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
    CHECK(f.tf.time().hour == 7);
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
    f.tf.onTimeChanged([&](TimeOfDay) { f.tf.remove(wb::Transition::Immediate); });
    f.key(wb::Key::Up);
    f.ctx.update(0);
    CHECK(gone);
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
    std::vector<TimeOfDay> changed;
    tf.onTimeChanged([&](TimeOfDay t) { changed.push_back(t); });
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
