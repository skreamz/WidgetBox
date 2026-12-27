// Context::setStrings and setRegion, and how every widget hears of them.
#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/region.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/theme.hpp"

namespace {

// Records its calls into a shared log, and measures as wide as the text of "Cut" is long.
struct Listener : wb::Widget {
    std::string name;
    std::vector<std::string>* log = nullptr;
    std::function<void()> onChange;
    int calls = 0, measured = 0, arranged = 0;
    wb::Size measure(wb::Size) override {
        ++measured;
        if (log) log->push_back("measure " + name);
        const float length = static_cast<float>(context()->strings().get(wb::StringId::EditCut).size());
        return {length * 10, 10};
    }
    void arrange(wb::Rect r) override {
        ++arranged;
        Widget::arrange(r);
    }

protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        out.role = wb::AccessRole::Button;
        out.name = context()->strings().get(wb::StringId::EditCut);
    }
    void themeChanged() override {
        if (log) log->push_back("theme " + name);
    }
    void stringsChanged() override {
        ++calls;
        if (log) log->push_back(name);
        if (onChange) onChange();
    }
};

wb::Strings withCut(std::string text) {
    wb::Strings s;
    CHECK_FALSE(s.set(wb::StringId::EditCut, std::move(text)));
    return s;
}

const std::string& cut(const wb::Context& ctx) { return ctx.strings().get(wb::StringId::EditCut); }

struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    Listener& w;
    int emitted = 0;
    Fixture() : win(ctx.createWindow({.size{400, 300}})), w(win.root().add<wb::Row>().add<Listener>()) {
        ctx.stringsChanged.connect([this] { ++emitted; });
        ctx.update(0);
    }
    wb::Region region(wb::Region r) {
        ctx.setRegion(wb::Region{});
        ctx.setRegion(std::move(r));
        return ctx.region();
    }
};

}  // namespace

TEST_CASE("a context starts in English with today's formats, and nothing is notified") {
    Fixture f;
    CHECK(cut(f.ctx) == "Cut");
    CHECK(f.ctx.region() == wb::Region{});
    CHECK(f.ctx.region().decimalSeparator == ".");
    CHECK(f.ctx.region().groupSeparator == ",");
    CHECK(f.ctx.region().firstWeekday == 0);
    CHECK(f.ctx.region().dateFormat == "YYYY-MM-DD");
    f.ctx.update(0);
    CHECK(f.w.calls == 0);
    CHECK(f.emitted == 0);
}

TEST_CASE("a language change reaches every widget once") {
    Fixture f;
    std::vector<std::string> log;
    const auto listen = [&log](Listener& l, std::string name) {
        l.name = std::move(name);
        l.log = &log;
    };
    listen(f.w, "first");
    auto& child = f.w.add<Listener>();
    listen(child, "child");
    auto& hidden = f.win.root().add<Listener>();
    hidden.setVisible(false, wb::Transition::Immediate);
    listen(hidden, "hidden");
    auto& popup = f.win.overlay().add<wb::Popup>();  // closed
    listen(popup.add<Listener>(), "in popup");
    wb::Window& second = f.ctx.createWindow({.size{200, 200}});
    listen(second.root().add<wb::Row>().add<Listener>(), "other window");
    f.ctx.update(0);
    log.clear();
    f.ctx.stringsChanged.connect([&] { log.push_back("signal"); });

    f.ctx.setStrings(withCut("Couper"));
    f.ctx.setStrings(withCut("Ausschneiden"));
    f.ctx.setRegion({.decimalSeparator = ","});
    // The values are there at once, the calls wait.
    CHECK(cut(f.ctx) == "Ausschneiden");
    CHECK(f.ctx.region().decimalSeparator == ",");
    CHECK(log.empty());
    f.ctx.setTheme(wb::themes::light());  // its step comes first
    f.ctx.update(0);
    std::vector<std::string> calls;
    std::size_t firstMeasure = log.size(), signal = log.size(), lastTheme = 0, firstCall = log.size();
    for (std::size_t i = 0; i < log.size(); ++i) {
        if (log[i].starts_with("measure ")) {
            firstMeasure = std::min(firstMeasure, i);
        } else if (log[i].starts_with("theme ")) {
            lastTheme = i;
        } else {
            if (log[i] == "signal") signal = i;
            firstCall = std::min(firstCall, i);
            calls.push_back(log[i]);
        }
    }
    CHECK(calls == std::vector<std::string>{"first", "child", "hidden", "in popup", "other window", "signal"});
    CHECK(lastTheme < firstCall);
    CHECK(firstMeasure < log.size());
    CHECK(signal < firstMeasure);
    CHECK(f.emitted == 1);

    log.clear();
    f.ctx.update(0);
    CHECK(log.empty());
    CHECK(f.emitted == 1);
}

TEST_CASE("setStrings always tells, the same region again does not") {
    Fixture f;
    f.ctx.setStrings({});
    f.ctx.update(0);
    CHECK(f.emitted == 1);
    f.ctx.setRegion({.firstWeekday = 6});
    f.ctx.update(0);
    CHECK(f.w.calls == 2);
    CHECK(f.emitted == 2);
    f.ctx.setRegion({.firstWeekday = 6});
    // The same once checked.
    f.ctx.setRegion({.decimalSeparator = "", .firstWeekday = 6});
    f.ctx.update(0);
    CHECK(f.w.calls == 2);
    CHECK(f.emitted == 2);
}

TEST_CASE("a language change lays out again") {
    Fixture f;
    CHECK(f.w.bounds().w == 30);
    f.ctx.render();
    CHECK_FALSE(f.ctx.needsRedraw());
    f.ctx.prepareFrame();
    REQUIRE(f.ctx.framePrepared());
    int measured = f.w.measured;
    f.ctx.setStrings(withCut("Couper"));
    CHECK(f.ctx.needsRedraw());
    CHECK_FALSE(f.ctx.framePrepared());
    f.ctx.update(0);
    CHECK(f.w.measured > measured);
    CHECK(f.w.bounds().w == 60);

    f.ctx.render();
    f.ctx.prepareFrame();
    REQUIRE(f.ctx.framePrepared());
    measured = f.w.measured;
    f.ctx.setRegion({.decimalSeparator = ","});
    CHECK(f.ctx.needsRedraw());
    CHECK_FALSE(f.ctx.framePrepared());
    f.ctx.update(0);
    CHECK(f.w.measured > measured);
}

TEST_CASE("a change made while one is delivered waits") {
    Fixture f;
    auto& later = f.win.root().add<Listener>();
    int fromWidget = 0, fromSignal = 0;
    std::vector<std::string> seen;
    f.w.onChange = [&] {
        if (fromWidget++ == 0) f.ctx.setStrings(withCut("two"));
    };
    f.ctx.stringsChanged.connect([&] {
        seen.push_back(cut(f.ctx));
        if (fromSignal++ == 1) f.ctx.setStrings(withCut("three"));
    });
    f.ctx.setStrings(withCut("one"));
    f.ctx.update(0);
    CHECK(f.w.calls == 1);
    CHECK(later.calls == 1);
    CHECK(f.emitted == 1);
    f.ctx.update(0);
    CHECK(f.w.calls == 2);
    CHECK(later.calls == 2);
    CHECK(f.emitted == 2);
    f.ctx.update(0);
    CHECK(f.w.calls == 3);
    CHECK(f.emitted == 3);
    f.ctx.update(0);
    CHECK(f.w.calls == 3);
    CHECK(f.emitted == 3);
    CHECK(seen == std::vector<std::string>{"two", "two", "three"});
}

TEST_CASE("a widget removed or added while a language change is delivered is not called") {
    Fixture f;
    auto& doomed = f.win.root().add<Listener>();
    std::vector<std::string> log;
    doomed.log = &log;
    doomed.add<Listener>().log = &log;
    Listener* added = nullptr;
    f.w.onChange = [&] {
        doomed.remove(wb::Transition::Immediate);
        added = &f.win.root().add<Listener>();
    };
    f.ctx.setStrings(withCut("Couper"));
    log.clear();
    f.ctx.update(0);
    CHECK(f.w.calls == 1);
    CHECK(log.empty());
    REQUIRE(added);
    CHECK(added->calls == 0);
    f.ctx.update(0);
    CHECK(added->calls == 0);
    CHECK(f.emitted == 1);
}

TEST_CASE("a throwing stringsChanged leaves the rest and the signal for the next update") {
    Fixture f;
    auto& later = f.win.root().add<Listener>();
    bool thrown = false;
    f.w.onChange = [&] {
        if (!std::exchange(thrown, true)) throw std::runtime_error("strings");
    };
    f.ctx.setStrings(withCut("Couper"));
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK(f.w.calls == 1);
    CHECK(later.calls == 0);
    CHECK(f.emitted == 0);
    f.ctx.update(0);
    CHECK(f.w.calls == 1);
    CHECK(later.calls == 1);
    CHECK(f.emitted == 1);
    f.ctx.update(0);
    CHECK(later.calls == 1);
    CHECK(f.emitted == 1);
}

TEST_CASE("shared strings keep the table they were taken from") {
    wb::Context ctx;
    const std::shared_ptr<const wb::Strings> english = ctx.sharedStrings();
    REQUIRE(english);
    CHECK(english.get() == &ctx.strings());
    ctx.setStrings(withCut("Couper"));
    CHECK(english->get(wb::StringId::EditCut) == "Cut");
    CHECK(ctx.sharedStrings()->get(wb::StringId::EditCut) == "Couper");
}

TEST_CASE("region values are checked") {
    Fixture f;
    // Good ones stay: one code point, whatever its length in UTF-8.
    const wb::Region french{
        .decimalSeparator = ",", .groupSeparator = "\u202f", .firstWeekday = 6, .dateFormat = "DD/MM/YYYY"};
    CHECK(f.region(french) == french);
    for (const char* good : {"'", ".", "\u2019", "\u066b", "\u00a0", "\u202f", "\u2009"}) {
        CAPTURE(good);
        CHECK(f.region({.decimalSeparator = good}).decimalSeparator == good);
        CHECK(f.region({.decimalSeparator = "\u00b7", .groupSeparator = good}).groupSeparator == good);
    }
    // A plain space stands between groups only: a typed sum has spaces of its own.
    CHECK(f.region({.groupSeparator = " "}).groupSeparator == " ");
    CHECK(f.region({.decimalSeparator = " "}).decimalSeparator == ".");

    for (const std::string& bad : std::vector<std::string>{"", "5", "-", "::", ",,", "+", "*", "/", "(", ")", "e", "E", "x", "\u00e9",
                                                           "\u0434", "\u0665", "\u2003", "\u3000", "\u2028", "\t", "\n", "\x7f", "\xc2\x85",
                                                           "\xff", "\xe2\x80", std::string(1, '\0')}) {
        CAPTURE(bad);
        CHECK(f.region({.decimalSeparator = bad, .firstWeekday = 2}) == wb::Region{.firstWeekday = 2});
        CHECK(f.region({.groupSeparator = bad, .firstWeekday = 2}) == wb::Region{.firstWeekday = 2});
    }
    for (int day : {-1, 7, 1000}) CHECK(f.region({.decimalSeparator = "'", .firstWeekday = day}).firstWeekday == 0);
    CHECK(f.region({.firstWeekday = -1, .dateFormat = "D.M.YYYY"}).dateFormat == "D.M.YYYY");

    for (const char* good : {"D MMMM YYYY", "MMM D, YYYY", "YYYYMMDD", "M/D/YYYY"}) {
        CAPTURE(good);
        CHECK(f.region({.dateFormat = good}).dateFormat == good);
    }
    // No year, month or day, one twice, or fields that run together.
    for (const char* bad : {"", "date", "DD/MM", "YYYY-MM", "YYYY-MM-DD D", "MMMM MM D YYYY", "DMYYYY", "YYYYMD"}) {
        CAPTURE(bad);
        CHECK(f.region({.dateFormat = bad}).dateFormat == "YYYY-MM-DD");
    }
}

TEST_CASE("the two separators of a region are never the same") {
    Fixture f;
    const auto separators = [&f](std::string decimal, std::string group) {
        const wb::Region r =
            f.region({.decimalSeparator = std::move(decimal), .groupSeparator = std::move(group)});
        return r.decimalSeparator + r.groupSeparator;
    };
    CHECK(f.region({.decimalSeparator = ","}).groupSeparator == ".");
    CHECK(f.region({.groupSeparator = "."}).groupSeparator == ",");
    CHECK(separators(",", ",") == ",.");
    CHECK(separators(".", ".") == ".,");
    CHECK(separators("'", "'") == "'.");
    // Also when a bad one fell back to its default.
    CHECK(separators(",", "") == ",.");
    CHECK(separators("", ".") == ".,");
}

TEST_CASE("one language change is one layout pass") {
    Fixture f;
    f.w.arranged = 0;
    f.ctx.setStrings(withCut("Couper"));
    f.ctx.update(0);
    CHECK(f.w.arranged == 1);
    f.ctx.update(0);
    CHECK(f.w.arranged == 1);
}

namespace {

// Keeps the text it was last told of, as a widget with a built text does.
struct Keeper : wb::Widget {
    std::string kept = "Cut";
    wb::Size measure(wb::Size) override { return {static_cast<float>(kept.size()) * 10, 10}; }

protected:
    void stringsChanged() override { kept = context()->strings().get(wb::StringId::EditCut); }
    void describeAccessibility(wb::AccessInfo& out) const override {
        out.role = wb::AccessRole::Button;
        out.name = kept;
    }
};

struct AwakeFixture : Fixture {
    wb::test::RecordingAccessBridge bridge;
    Keeper& keeper;
    AwakeFixture() : keeper(win.root().add<wb::Row>().add<Keeper>()) {
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        ctx.update(0);
        ctx.render();
        REQUIRE_FALSE(ctx.needsRedraw());
    }
    ~AwakeFixture() { ctx.setAccessibilityBridge(nullptr); }
    std::string spokenName() {
        const wb::AccessNode* n = ctx.accessibilityTree()->node({keeper.serial(), 0});
        return n ? n->info.name : std::string();
    }
};

}  // namespace

TEST_CASE("strings set while a change is delivered keep the app awake until they are shown") {
    AwakeFixture f;
    SUBCASE("in the signal") {
        f.ctx.stringsChanged.connect([&] {
            if (f.emitted == 1) f.ctx.setStrings(withCut("Ausschneiden"));
        });
    }
    SUBCASE("in a widget") {
        f.w.onChange = [&] {
            if (f.w.calls == 2) f.ctx.setStrings(withCut("Ausschneiden"));
        };
        f.ctx.setStrings(withCut("Couper"));
        f.ctx.update(0);
        f.ctx.render();
        REQUIRE_FALSE(f.ctx.needsRedraw());
        f.emitted = 0;
    }
    f.ctx.setStrings(withCut("Taglia"));
    f.ctx.update(0);
    f.ctx.render();
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    CHECK(f.keeper.kept == "Ausschneiden");
    CHECK(f.keeper.bounds().w == 120);  // though it does not invalidate its layout itself
    CHECK(f.spokenName() == "Ausschneiden");
    CHECK(f.ctx.needsRedraw());
    f.ctx.render();
    CHECK_FALSE(f.ctx.needsRedraw());
}

TEST_CASE("a prepared frame keeps the request of strings that are still to be delivered") {
    AwakeFixture f;
    f.ctx.stringsChanged.connect([&] {
        if (f.emitted == 1) f.ctx.setStrings(withCut("Ausschneiden"));
    });
    f.ctx.setStrings(withCut("Couper"));
    f.ctx.update(0);
    f.ctx.prepareFrame();
    f.ctx.render();
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    f.ctx.prepareFrame();
    f.ctx.render();
    CHECK_FALSE(f.ctx.needsRedraw());
}

TEST_CASE("a throwing stringsChanged keeps the app awake for the widgets after it") {
    AwakeFixture f;
    f.w.onChange = [&] {
        if (f.w.calls == 1) throw std::runtime_error("strings");
    };
    f.ctx.setStrings(withCut("Couper"));
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    f.ctx.render();
    CHECK(f.keeper.kept == "Cut");
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    f.ctx.render();
    CHECK(f.keeper.kept == "Couper");
    CHECK(f.keeper.bounds().w == 60);
    CHECK(f.spokenName() == "Couper");
    CHECK_FALSE(f.ctx.needsRedraw());
}

TEST_CASE("a frame rendered inside an update that then throws does not let the app sleep") {
    AwakeFixture f;
    f.ctx.update(0);
    f.ctx.render();
    REQUIRE_FALSE(f.ctx.needsRedraw());
    const int measured = f.w.measured;
    f.ctx.post([&] {
        f.w.invalidateLayout();
        f.ctx.render();
        throw std::runtime_error("job");
    });
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    REQUIRE(f.w.measured == measured);
    CHECK(f.ctx.needsRedraw());  // the layout is still owed
    f.ctx.render();
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    CHECK(f.w.measured > measured);
    f.ctx.render();
    CHECK_FALSE(f.ctx.needsRedraw());
}

TEST_CASE("a text size set while strings are delivered keeps the app awake") {
    // The strings step comes after the one that compares the font factor.
    // Learns its width only from themeChanged, and does not invalidate its layout.
    struct Sized : wb::Widget {
        float width = 10;
        wb::Size measure(wb::Size) override { return {width, 10}; }
        void themeChanged() override { width = 10 * fontFactor(); }
    };
    AwakeFixture f;
    auto& sized = f.win.root().add<wb::Row>().add<Sized>();
    f.ctx.setTextScaleSettings({.followSystem = true, .maxScale = 3});
    f.ctx.stringsChanged.connect([&] { f.ctx.setSystemTextScale(2); });
    int factors = 0;
    f.ctx.fontFactorChanged.connect([&] { ++factors; });
    f.ctx.setStrings(withCut("Couper"));
    f.ctx.update(0);
    f.ctx.render();
    CHECK(factors == 0);
    CHECK(sized.bounds().w == 10);
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    CHECK(sized.bounds().w == 20);
    f.ctx.render();
    CHECK(factors == 1);
    CHECK_FALSE(f.ctx.needsRedraw());
}
