// HUD demo (Layer 3a): a game-style HUD showing the animation work. A health ValueBar (a gain
// bar and a lagging bar behind it) and a score Counter react to the Damage, Heal and Score
// buttons; an icon spins under the animate() builder; Pause shows and hides a panel, its show
// animated in code (scale and fade) and its hide by the theme's on-disappear trigger. The menu's
// slide-in, the buttons' hover wiggle and that fade-out are @animation blocks in hud.wbtheme.
//
// hud.wbtheme lives next to this file (WB_HUD_THEME_DIR, or the WIDGETBOX_THEME_DIR environment
// variable). Edit it while the example runs: the change shows within half a second.
//
// The smoke test (WIDGETBOX_APP_HEADLESS) presses Damage once and, after its frames, checks that
// the HUD animated: it returns 1 (hud-check-failed) unless the value is 83, the fill has moved
// off 100 towards it, the lagging bar has not fallen behind the fill, and the icon has turned.
#include <cstdio>
#include <exception>
#include <string>
#include <string_view>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>

#include <widgetbox/animation.hpp>
#include <widgetbox/app.hpp>
#include <widgetbox/easing.hpp>
#include <widgetbox/hud.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/widgets.hpp>

namespace {

std::string themeDir() {
    if (const char* dir = SDL_getenv("WIDGETBOX_THEME_DIR"); dir && *dir) return dir;
    return WB_HUD_THEME_DIR;
}

}  // namespace

int main() try {
    wb::App app{"HUD demo", {720, 480}};
    wb::Context& ctx = app.context();
    wb::ThemeFile& file = app.loadTheme(themeDir() + "/hud.wbtheme");
    ctx.setTheme(file.theme());

    auto& page = app.window().root().add<wb::Row>();
    page.setSpacing(24);
    page.setPadding(wb::Insets::all(24));

    // The menu: its on-appear animation staggers the four buttons in.
    auto& menu = page.add<wb::Column>();
    menu.setTag("menu");
    menu.setSpacing(8);
    for (const char* name : {"Play", "Options", "Credits", "Quit"}) {
        auto& b = menu.add<wb::Button>(name);
        if (std::string_view(name) == "Quit") b.onClick([&app] { app.quit(); });
    }

    auto& hud = page.add<wb::Column>();
    hud.layout().stretch = 1;
    hud.setSpacing(12);

    auto& top = hud.add<wb::Row>();
    top.setSpacing(12);
    auto& icon = top.add<wb::Panel>();
    icon.layout().preferred = wb::Size{32, 32};
    icon.layout().crossAlign = wb::Align::Center;
    top.add<wb::Label>("Health");
    auto& health = top.add<wb::ValueBar>();
    health.setRange(0, 100).setValueImmediate(100);
    health.layout().stretch = 1;
    health.layout().preferred.h = 20;
    health.layout().crossAlign = wb::Align::Center;
    top.add<wb::Label>("Score");
    auto& score = top.add<wb::Counter>();
    score.setGrouping(true).setReserveDigits(7);

    // The icon spins forever: duration and ease shape the track added after them. The builder
    // starts it when the statement ends.
    wb::animate(icon).duration(2).ease(wb::Ease::Linear).rotate(0, 360).repeat(-1);

    auto& buttons = hud.add<wb::Row>();
    buttons.setSpacing(8);
    auto& damage = buttons.add<wb::Button>("Damage");
    auto& heal = buttons.add<wb::Button>("Heal");
    auto& points = buttons.add<wb::Button>("Score");
    auto& pauseButton = buttons.add<wb::Button>("Pause");
    damage.onClick([&] { health.setValue(health.value() - 17); });
    heal.onClick([&] { health.setValue(health.value() + 25); });
    points.onClick([&] { score.setValue(score.value() + 1250); });

    // Pause: show animates in code, hide runs the theme's on-disappear (Panel.pause).
    auto& pause = hud.add<wb::Panel>();
    pause.setTag("pause");
    pause.add<wb::Label>("Paused");
    pause.setVisible(false, wb::Transition::Immediate);
    pauseButton.onClick([&] {
        if (pause.visible()) {
            pause.setVisible(false);
        } else {
            pause.setVisible(true);
            wb::animate(pause).scale(0.9f, 1).fade(0, 1);
        }
    });

    const bool smoke = SDL_getenv("WIDGETBOX_APP_HEADLESS") != nullptr &&
                       SDL_getenv("WIDGETBOX_APP_SMOKE_ITERATIONS") != nullptr;
    if (smoke) damage.clicked.emit();
    const int code = app.run();
    if (smoke && code == 0) {
        const float shown = health.displayedValue();
        const bool animated = health.value() == 83 && shown < 100 && shown >= 83 &&
                              health.trailingValue() >= shown && icon.renderTransform().rotate > 0 &&
                              ctx.animator().running() > 0;
        if (!animated) {
            SDL_Log("hud-check-failed");
            return 1;
        }
        SDL_Log("hud-ready");
    }
    return code;
} catch (const std::exception& e) {
    std::fprintf(stderr, "hud_demo: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n",
                 e.what());
    return 1;
}
