#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// Records its themeChanged calls (into a shared log too, for the order) and runs onChange.
struct Watcher : wb::Widget {
    int calls = 0;
    std::vector<const Watcher*>* log = nullptr;
    std::function<void()> onChange;
    float seenFontSize = 0;
    float width = 10;
    wb::Size measure(wb::Size) override { return {width, 10}; }

protected:
    void themeChanged() override {
        ++calls;
        seenFontSize = style().fontSize;
        if (log) log->push_back(this);
        if (onChange) onChange();
    }
};

// A MonoTestFont whose fontsGeneration() is settable (a face added).
struct GrowingFont : wb::MonoTestFont {
    std::uint64_t generation = 0;
    std::uint64_t fontsGeneration() const override { return generation; }
};

struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    Watcher& w;
    int emitted = 0;
    Fixture() : win(ctx.createWindow({.size{400, 300}})), w(win.root().add<Watcher>()) {
        ctx.themeChanged.connect([this] { ++emitted; });
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("setTheme calls themeChanged and emits the signal once, in the next update") {
    Fixture f;
    CHECK(f.w.calls == 0);
    CHECK(f.emitted == 0);
    f.ctx.setTheme(wb::themes::light());
    CHECK(f.w.calls == 0);  // not from setTheme itself
    f.ctx.update(0);
    CHECK(f.w.calls == 1);
    CHECK(f.emitted == 1);
    f.ctx.update(0);
    CHECK(f.w.calls == 1);
    CHECK(f.emitted == 1);
    // Two in one update: once.
    f.ctx.setTheme(wb::themes::dark());
    f.ctx.setTheme(wb::themes::light(), 0.5f);
    f.ctx.update(0);
    CHECK(f.w.calls == 2);
    CHECK(f.emitted == 2);
    f.ctx.update(0.1);
    CHECK(f.emitted == 2);
}

TEST_CASE("the widgets hear of the theme before the signal, parents before children, in every window") {
    Fixture f;
    std::vector<const Watcher*> log;
    std::vector<std::string> order;
    f.w.log = &log;
    auto& inner = f.win.root().add<wb::Column>().add<Watcher>();
    inner.log = &log;
    auto& child = inner.add<Watcher>();
    child.log = &log;
    wb::Window& second = f.ctx.createWindow({.size{200, 200}});
    auto& other = second.root().add<Watcher>();
    other.log = &log;
    f.ctx.themeChanged.connect([&] { order.push_back("signal after " + std::to_string(log.size())); });
    f.ctx.setTheme(wb::themes::light());
    f.ctx.update(0);
    REQUIRE(log.size() == 4);
    CHECK(log[0] == &f.w);
    CHECK(log[1] == &inner);
    CHECK(log[2] == &child);
    CHECK(log[3] == &other);
    CHECK(order == std::vector<std::string>{"signal after 4"});
}

TEST_CASE("a new font or font provider counts as a theme change") {
    Fixture f;
    auto font = std::make_unique<GrowingFont>();
    GrowingFont& fonts = *font;
    f.ctx.setFontProvider(std::move(font));
    f.ctx.update(0);
    CHECK(f.w.calls == 1);
    CHECK(f.emitted == 1);
    f.ctx.update(0);
    CHECK(f.emitted == 1);
    // A face added.
    ++fonts.generation;
    f.ctx.update(0);
    CHECK(f.w.calls == 2);
    CHECK(f.emitted == 2);
    f.ctx.update(0);
    CHECK(f.emitted == 2);
    // A theme and a font in one update: once.
    ++fonts.generation;
    f.ctx.setTheme(wb::themes::light());
    f.ctx.update(0);
    CHECK(f.emitted == 3);
    // Back to the default provider.
    f.ctx.setFontProvider(nullptr);
    f.ctx.update(0);
    CHECK(f.emitted == 4);
}

TEST_CASE("a handler that sets the theme again is heard in the next update, not recursively") {
    Fixture f;
    int fromSignal = 0, fromWidget = 0;
    f.ctx.themeChanged.connect([&] {
        if (fromSignal++ == 0) f.ctx.setTheme(wb::themes::dark());
    });
    f.w.onChange = [&] {
        if (fromWidget++ == 0) f.ctx.setTheme(wb::themes::light());
    };
    f.ctx.setTheme(wb::themes::light());
    f.ctx.update(0);
    CHECK(f.emitted == 1);
    CHECK(f.w.calls == 1);
    f.ctx.update(0);
    CHECK(f.emitted == 2);
    CHECK(f.w.calls == 2);
    f.ctx.update(0);
    CHECK(f.emitted == 2);
    CHECK(f.w.calls == 2);
}

TEST_CASE("a widget removed or added by an earlier handler is not called") {
    Fixture f;
    auto& doomed = f.win.root().add<Watcher>();
    auto& doomedChild = doomed.add<Watcher>();
    Watcher* added = nullptr;
    f.w.onChange = [&] {
        doomed.remove(wb::Transition::Immediate);
        added = &f.win.root().add<Watcher>();
    };
    f.ctx.setTheme(wb::themes::light());
    CHECK(doomedChild.calls == 0);
    f.ctx.update(0);
    CHECK(f.w.calls == 1);
    REQUIRE(added);
    CHECK(added->calls == 0);
    CHECK(f.win.root().children().size() == 2);  // the removal went through
    f.w.onChange = nullptr;
    f.ctx.setTheme(wb::themes::dark());
    f.ctx.update(0);
    CHECK(added->calls == 1);
}

TEST_CASE("what a widget changes in themeChanged is laid out in the same update") {
    Fixture f;
    auto& row = f.win.root().add<wb::Row>();
    auto& w = row.add<Watcher>();
    f.ctx.update(0);
    CHECK(w.bounds().w == 10);
    w.onChange = [&] {
        w.width = 42;
        w.invalidateLayout();
    };
    f.ctx.setTheme(wb::themes::light());
    f.ctx.update(0);
    CHECK(w.bounds().w == 42);
}

TEST_CASE("a ThemeFile reload notifies once, with the reloaded styles resolved") {
    wb::Context ctx;
    auto files = std::make_shared<std::map<std::string, std::string>>();
    (*files)["theme.wbtheme"] = "@base dark;\nWidget { font-size: 20; }";
    wb::ThemeFileOptions options;
    options.watch = false;
    options.read = [files](const std::string& path) -> std::optional<std::string> {
        if (auto it = files->find(path); it != files->end()) return it->second;
        return std::nullopt;
    };
    wb::ThemeFile file(ctx, "theme.wbtheme", options);
    REQUIRE(file.ok());
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    auto& w = win.root().add<Watcher>();
    int emitted = 0;
    ctx.themeChanged.connect([&] { ++emitted; });
    ctx.setTheme(file.theme());
    ctx.update(0);
    CHECK(emitted == 1);
    CHECK(w.seenFontSize == 20);
    (*files)["theme.wbtheme"] = "@base dark;\nWidget { font-size: 30; }";
    REQUIRE(file.reload());
    ctx.update(0);
    CHECK(emitted == 2);
    CHECK(w.calls == 2);
    CHECK(w.seenFontSize == 30);  // the in-place reload resolved before the call
    ctx.update(0);
    CHECK(emitted == 2);
    // A failed reload changes nothing.
    (*files)["theme.wbtheme"] = "Widget {";
    CHECK_FALSE(file.reload());
    ctx.update(0);
    CHECK(emitted == 2);
}

TEST_CASE("a subtree's setTheme calls that subtree only, and emits the signal") {
    Fixture f;
    auto& col = f.win.root().add<wb::Column>();
    auto& a = col.add<Watcher>();
    auto& b = col.add<wb::Column>().add<Watcher>();
    f.ctx.update(0);
    col.setTheme(wb::themes::light());
    f.ctx.update(0);
    CHECK(a.calls == 1);
    CHECK(b.calls == 1);
    CHECK(f.w.calls == 0);  // the sibling outside the subtree
    CHECK(f.emitted == 1);
    f.ctx.update(0);
    CHECK(f.emitted == 1);
    // A subtree change and a Context-wide change in one update: one call each, one signal.
    col.setTheme(wb::themes::dark());
    f.ctx.setTheme(wb::themes::light());
    f.ctx.update(0);
    CHECK(a.calls == 2);
    CHECK(b.calls == 2);
    CHECK(f.w.calls == 1);
    CHECK(f.emitted == 2);
}

TEST_CASE("an in-place edit of a theme in use calls the widgets using it") {
    Fixture f;
    auto global = std::make_shared<wb::Theme>(*wb::themes::dark());
    auto local = std::make_shared<wb::Theme>(*wb::themes::light());
    f.ctx.setTheme(global);
    auto& col = f.win.root().add<wb::Column>();
    col.setTheme(local);
    auto& inner = col.add<Watcher>();
    f.ctx.update(0);
    const int base = f.emitted, outer = f.w.calls, in = inner.calls;
    // The subtree's theme: only its widgets re-resolve.
    local->rule({.type = "Widget"}, wb::StylePatch{.fontSize = 31.f});
    f.ctx.update(0);
    CHECK(inner.calls == in + 1);
    CHECK(inner.seenFontSize == 31);
    CHECK(f.w.calls == outer);
    CHECK(f.emitted == base + 1);
    // The Context's theme: the widgets outside the subtree.
    global->rule({.type = "Widget"}, wb::StylePatch{.fontSize = 17.f});
    f.ctx.update(0);
    CHECK(f.w.calls == outer + 1);
    CHECK(f.w.seenFontSize == 17);
    CHECK(inner.calls == in + 1);
    CHECK(f.emitted == base + 2);
    f.ctx.update(0);
    CHECK(f.emitted == base + 2);
}

TEST_CASE("a throwing themeChanged leaves the rest and the signal for the next update") {
    Fixture f;
    auto& later = f.win.root().add<Watcher>();
    bool thrown = false;
    f.w.onChange = [&] {
        if (!std::exchange(thrown, true)) throw std::runtime_error("theme");
    };
    f.ctx.setTheme(wb::themes::light());
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK(f.w.calls == 1);
    CHECK(later.calls == 0);
    CHECK(f.emitted == 0);
    f.ctx.update(0);
    CHECK(f.w.calls == 1);  // not called again
    CHECK(later.calls == 1);
    CHECK(f.emitted == 1);
    f.ctx.update(0);
    CHECK(later.calls == 1);
    CHECK(f.emitted == 1);
}

TEST_CASE("popup content that takes its theme from its anchor hears of the anchor's theme changing") {
    Fixture f;
    auto local = std::make_shared<wb::Theme>(*wb::themes::light());
    auto& anchor = f.win.root().add<wb::Column>();
    anchor.setTheme(local);
    auto& popup = f.win.overlay().add<wb::Popup>();
    auto& inside = popup.add<Watcher>();
    popup.open(anchor);
    f.ctx.update(0);
    const int base = f.emitted, outer = f.w.calls, in = inside.calls;
    // An in-place edit of the anchor's theme: the popup's content re-resolves through its anchor.
    local->rule({.type = "Widget"}, wb::StylePatch{.fontSize = 29.f});
    f.ctx.update(0);
    CHECK(inside.calls == in + 1);
    CHECK(inside.seenFontSize == 29);
    CHECK(f.w.calls == outer);  // outside the anchor's theme
    CHECK(f.emitted == base + 1);
    f.ctx.update(0);
    CHECK(inside.calls == in + 1);
    CHECK(f.emitted == base + 1);
    // Another theme on the anchor: the popup's content hears of that too, once.
    auto other = std::make_shared<wb::Theme>(*wb::themes::dark());
    other->rule({.type = "Widget"}, wb::StylePatch{.fontSize = 23.f});
    anchor.setTheme(other);
    f.ctx.update(0);
    CHECK(inside.calls == in + 2);
    CHECK(inside.seenFontSize == 23);
    CHECK(f.w.calls == outer);
    CHECK(f.emitted == base + 2);
}

TEST_CASE("a theme set while a change is delivered keeps the app awake until it is heard") {
    Fixture f;
    // Learns its width only from themeChanged, and does not invalidate its layout.
    auto& later = f.win.root().add<wb::Row>().add<Watcher>();
    later.onChange = [&] { later.width = later.calls == 1 ? 20.f : 30.f; };
    f.ctx.update(0);
    f.ctx.render();
    REQUIRE_FALSE(f.ctx.needsRedraw());
    SUBCASE("in a widget") {
        f.w.onChange = [&] {
            if (f.w.calls == 1) f.ctx.setTheme(wb::themes::dark());
        };
    }
    SUBCASE("in the signal") {
        f.ctx.themeChanged.connect([&] {
            if (f.emitted == 1) f.ctx.setTheme(wb::themes::dark());
        });
    }
    f.ctx.setTheme(wb::themes::light());
    f.ctx.update(0);
    f.ctx.render();
    CHECK(later.calls == 1);
    CHECK(later.bounds().w == 20);
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    CHECK(later.calls == 2);
    CHECK(later.bounds().w == 30);
    CHECK(f.ctx.needsRedraw());
    f.ctx.render();
    CHECK_FALSE(f.ctx.needsRedraw());
}

TEST_CASE("a throwing themeChanged keeps the app awake for the widgets after it") {
    Fixture f;
    auto& later = f.win.root().add<Watcher>();
    f.w.onChange = [&] {
        if (f.w.calls == 1) throw std::runtime_error("theme");
    };
    f.ctx.setTheme(wb::themes::light());
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    f.ctx.render();
    CHECK(later.calls == 0);
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    f.ctx.render();
    CHECK(later.calls == 1);
    CHECK(f.emitted == 1);
    CHECK_FALSE(f.ctx.needsRedraw());
}

TEST_CASE("a font added while a change is delivered keeps the app awake until it is heard") {
    Fixture f;
    auto font = std::make_unique<GrowingFont>();
    GrowingFont& fonts = *font;
    f.ctx.setFontProvider(std::move(font));
    f.ctx.update(0);
    f.ctx.render();
    REQUIRE_FALSE(f.ctx.needsRedraw());
    const int told = f.w.calls, emitted = f.emitted;
    int expected = 0;
    SUBCASE("in stringsChanged") {
        f.ctx.stringsChanged.connect([&] { ++fonts.generation; });
        f.ctx.setStrings({});
        expected = 1;
    }
    SUBCASE("in themeChanged") {
        f.w.onChange = [&] {
            if (f.w.calls == told + 1) ++fonts.generation;
        };
        f.ctx.setTheme(wb::themes::light());
        expected = 2;  // the theme, then the font
    }
    f.ctx.update(0);
    f.ctx.render();
    CHECK(f.emitted == emitted + expected - 1);
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    f.ctx.render();
    CHECK(f.w.calls == told + expected);
    CHECK(f.emitted == emitted + expected);
    CHECK_FALSE(f.ctx.needsRedraw());
}

TEST_CASE("an update left by a throwing slot keeps the app awake until one is finished") {
    Fixture f;
    auto& w = f.win.root().add<wb::Row>().add<Watcher>();
    f.ctx.setTextScaleSettings({.followSystem = true, .maxScale = 3});
    f.ctx.update(0);
    f.ctx.render();
    REQUIRE_FALSE(f.ctx.needsRedraw());
    REQUIRE(w.bounds().w == 10);
    int thrown = 0;
    const auto slot = [&] {
        w.width = 77;
        w.invalidateLayout();
        if (thrown++ == 0) throw std::runtime_error("slot");
    };
    SUBCASE("of themeChanged") {
        f.ctx.themeChanged.connect(slot);
        f.ctx.setTheme(wb::themes::light());
    }
    SUBCASE("of fontFactorChanged") {
        f.ctx.fontFactorChanged.connect(slot);
        f.ctx.setSystemTextScale(2);
    }
    SUBCASE("of stringsChanged") {
        f.ctx.stringsChanged.connect(slot);
        f.ctx.setStrings({});
    }
    SUBCASE("a posted job") {
        f.ctx.post(slot);
    }
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    f.ctx.render();
    CHECK(w.bounds().w == 10);  // left before the layout
    CHECK(f.ctx.needsRedraw());
    f.ctx.render();
    CHECK(f.ctx.needsRedraw());  // until an update, however many frames are drawn
    f.ctx.update(0);
    CHECK(w.bounds().w == 77);
    f.ctx.render();
    CHECK_FALSE(f.ctx.needsRedraw());
    CHECK(thrown == 1);
}

TEST_CASE("only an exception counts as an unfinished update") {
    Fixture f;
    f.ctx.render();
    REQUIRE_FALSE(f.ctx.needsRedraw());
    SUBCASE("a render inside an update clears the request") {
        bool awake = true;
        f.ctx.post([&] {
            f.ctx.requestRedraw();
            f.ctx.render();
            awake = f.ctx.needsRedraw();
        });
        f.ctx.update(0);
        CHECK_FALSE(awake);
    }
    SUBCASE("an update refused inside an update") {
        f.ctx.post([&] { f.ctx.update(0); });
        f.ctx.update(0);
    }
    SUBCASE("a suspended render clears the request also after an exception") {
        f.ctx.suspend();
        f.ctx.post([] { throw std::runtime_error("job"); });
        CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
        f.ctx.requestRedraw();
        f.ctx.render();
        CHECK_FALSE(f.ctx.needsRedraw());
        f.ctx.resume();
        CHECK(f.ctx.needsRedraw());
        f.ctx.update(0);
        f.ctx.render();
    }
    CHECK_FALSE(f.ctx.needsRedraw());
    f.ctx.update(0);
    f.ctx.render();
    CHECK_FALSE(f.ctx.needsRedraw());
}
