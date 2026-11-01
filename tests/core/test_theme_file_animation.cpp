#include <doctest/doctest.h>

#include <map>
#include <memory>
#include <optional>
#include <string>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widgets.hpp"

// Layer 3a: hot reload of a theme file's animations replaces the running ones by name.

using doctest::Approx;

namespace {

// A looping pulse, opacity 1 to 0.5, linear, `seconds` per iteration, played on hover.
std::string pulseTheme(const char* seconds) {
    return std::string("@base dark;\n@animation pulse {\n    duration: ") + seconds +
           ";\n    repeat: infinite;\n    ease: linear;\n    from { opacity: 1 }\n    to { opacity: 0.5 }\n}\n"
           "Button:hover { on-enter: pulse }\n";
}

// A theme file served from memory (watch off), a window and a hovered Button whose pulse has
// run 0.3 s.
struct Scene {
    std::shared_ptr<std::map<std::string, std::string>> files = std::make_shared<std::map<std::string, std::string>>();
    wb::Context ctx;
    std::optional<wb::ThemeFile> file;
    wb::Button* button = nullptr;

    Scene() {
        (*files)["anim.wbtheme"] = pulseTheme("1");
        file.emplace(ctx, "anim.wbtheme",
                     wb::ThemeFileOptions{.watch = false,
                                          .read = [map = files](const std::string& p) -> std::optional<std::string> {
                                              auto it = map->find(p);
                                              if (it == map->end()) return std::nullopt;
                                              return it->second;
                                          }});
        REQUIRE(file->ok());
        ctx.setTheme(file->theme());
        auto& win = ctx.createWindow({.size{400, 300}});
        auto& canvas = win.root().add<wb::Canvas>();
        button = &canvas.add<wb::Button>("go");
        button->layout().offsets = {0, 0, 100, 20};
        ctx.update(0);
        wb::test::setState(*button, wb::Hovered);
        ctx.update(0);
        ctx.update(0.3);
        REQUIRE(ctx.animator().running() == 1);
        REQUIRE(button->opacity() == Approx(0.85));
    }
    ~Scene() { file.reset(); }  // before the Context
};

}  // namespace

TEST_CASE("a hot reload retimes a running looping animation") {
    Scene s;
    (*s.files)["anim.wbtheme"] = pulseTheme("2");
    CHECK(s.file->reload());
    CHECK(s.file->ok());
    s.ctx.update(0.1);
    // The new definition at the same elapsed time, 0.4 s: 1 - 0.5 * 0.2 (the old one gives 0.8).
    CHECK(s.button->opacity() == Approx(0.9));
    CHECK(s.ctx.animator().running() == 1);
    s.ctx.update(1.6);  // 2.0 s: the second iteration starts at 1 again
    CHECK(s.button->opacity() == Approx(1));
    s.ctx.update(0.4);
    CHECK(s.button->opacity() == Approx(0.9));
}

TEST_CASE("a reload that removes an animation stops its instances with revert") {
    Scene s;
    (*s.files)["anim.wbtheme"] = "@base dark;\nButton:hover { radius: 3 }\n";
    CHECK(s.file->reload());
    s.ctx.update(0.1);
    CHECK(s.ctx.animator().running() == 0);
    CHECK(s.button->opacity() == Approx(1));  // reverted to its value before the start
    CHECK(s.file->theme()->animationNames().empty());
}

TEST_CASE("a failed reload keeps the running animations") {
    Scene s;
    (*s.files)["anim.wbtheme"] = pulseTheme("2") + "Button { radius: }\n";
    CHECK_FALSE(s.file->reload());
    CHECK_FALSE(s.file->ok());
    s.ctx.update(0.1);
    CHECK(s.ctx.animator().running() == 1);
    CHECK(s.button->opacity() == Approx(0.8));  // the old definition at 0.4 s
    CHECK(s.file->theme()->animation("pulse"));
}
