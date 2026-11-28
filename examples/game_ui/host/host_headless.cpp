// The headless host: no window and no GPU. The Context lays out and paints every frame
// (Context::paintWindow) and nothing is drawn. Used with --headless, and by the SDL3 host when no
// SDL_GPU device can be created. Frames step a fixed 1/60 s.
#include <cstdint>
#include <optional>
#include <string>

#include <SDL3/SDL_log.h>

#include <widgetbox/context.hpp>
#include <widgetbox/sdl3.hpp>
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif

#include "core/game_ui.hpp"
#include "core/world.hpp"
#include "host/options.hpp"
#include "host/tour.hpp"

namespace game::host {

int runHeadless(const Options& o) {
    wb::Context ctx;
#if WB_SDL3_HAS_TEXT
    wb::text::install(ctx);
#endif
    wb::Window& main = ctx.createWindow({.title = "WidgetBox game UI", .size{kWindowW, kWindowH}});
    GameWorld world;
    const std::string theme = readTheme();
    GameUi ui(ctx, main, world, GameUiOptions{.themeText = theme, .tour = o.tour});
    logThemeDiagnostics(ui);

    std::optional<Tour> tour;
    if (o.tour) {
        tour.emplace(TourHost{
            .ctx = ctx,
            .main = main,
            .ui = ui,
            .world = world,
            .renderer = "headless",
            .rayPointer =
                [&](wb::Vec2 p, bool down, bool up) {
                    if (routeTerminalRay(ui, world, p, main.layoutSize(), main.layoutSize(), down, up)) return;
                    const auto a = down ? wb::PointerAction::Down : up ? wb::PointerAction::Up : wb::PointerAction::Move;
                    ctx.queueEvent(main.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0, 0});
                },
        });
    }

    for (std::uint64_t frame = 0; !ui.finished(); ++frame) {
        if (o.frames && frame >= o.frames) break;
        if (tour) {
            tour->frame();
            if (tour->done() && (o.exitAfter || tour->failed())) break;
        }
        ui.update(kFixedDt);
        ctx.update(kFixedDt);
        ctx.fonts().beginFrame();
        ctx.paintWindow(main);
        if (wb::Window* term = ui.terminalWindow()) ctx.paintWindow(*term);
    }
    if (tour && tour->failed()) return 1;
    if (tour && o.exitAfter && !tour->done()) {
        SDL_Log("game-ui-check-failed tour the frame limit came before the tour's end");
        return 1;
    }
    return ui.exitCode();
}

}  // namespace game::host
