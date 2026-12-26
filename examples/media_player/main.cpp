// Media player: a music player for an invented service ("Auralis") with a library of made-up
// albums (library.cpp: a fixed album table, seeded track titles and lengths, cover art generated
// in code), simulated playback and a spectrum the example paints itself. No audio plays and
// every name is invented. main.cpp parses the flags and runs the loop; player.cpp builds the
// window (player.hpp) and keeps it in step with playback; smoke.cpp holds the --exit run;
// widgets.cpp the example's own widgets.
//
// - Two layouts, switched live as the window's width crosses kNarrowBelow (720 layout units; the
//   shell column's resized signal, so a resize switches within the same frame):
//   - Wide: a sidebar (Library and Now Playing, checkable Buttons in a ButtonGroup with the
//     current page's checked; recently played albums), the album grid (a GridView of generated
//     covers, the opening album selected) above the selected album's card (cover, details, a
//     Play pill and its tracks in a TableView), the now-playing panel on the right (from
//     kNowPlayingPanelFrom, 1080: a large cover, the spectrum, the next three tracks) and a
//     transport bar at the bottom (like, a checkable Button; previous, play/pause, next, a seek
//     Slider with the times, mute and, from a window 900 wide, a volume Slider). Now Playing in
//     the sidebar shows the panel's view large in the middle. When the middle column is at least
//     700 wide the album's cover and details sit beside its tracks, otherwise above them.
//   - Narrow (a phone, --narrow opens at 390 x 844): one view at a time (Library, Album, Now
//     Playing) under a header, a bottom tab bar (a ButtonGroup, as the sidebar's), and a
//     mini-player (cover, title, play, next and a thin progress bar; a tap opens Now Playing)
//     above it on the first two views. Now Playing carries its own seek, transport and volume
//     controls. A horizontal swipe on the view moves to the neighbouring one (a PanRecognizer:
//     the grid and the list scroll only vertically, so a sideways pan is the page's). Every
//     button, slider and track row is at least 44 units tall here (touch-sized targets).
//   The grid's cell size and the track table's column widths follow the width: the grid
//   (GridView::setMinCellWidth) fits whole columns of cells at least as wide as the widest album
//   title (and 140), widened to fill the row, each a square cover over its title's line
//   (setCellHeightForWidth); the number and time columns fit their widest text over every track
//   (ColumnSizing::FitContent) and the title column takes the rest (Stretch), beside the
//   scrollbar's own room (ScrollbarGutter::Stable). The Now Playing cover stays square
//   (LayoutParams::aspectRatio).
// - Theme: media_player.wbtheme, read in place with hot reload (WIDGETBOX_THEME_DIR overrides the
//   folder): the built-in dark rules over the example's tokens with an amber accent, and the
//   example's rules. The icons are SVG files (icons/) drawn as skins of the example's Icon
//   widget, tinted per tag, so icon buttons are Buttons holding an Icon.
// - Long press (a touch held still) on a track opens its menu (Play now, Play next, Add to
//   queue: the track table's context menu, which item views open on a touch hold; a right click
//   opens it too); the last two and the like button post toasts (2 s on a phone, where they
//   cover the tab bar while they show).
// - Window: F11 toggles fullscreen and Escape leaves it; the screen stays on only while the window
//   is fullscreen (App::setKeepAwake from Window::stateChanged). The window is never narrower
//   than the narrow layout (AppOptions::minSize).
// - Time: in a normal run an onTick handler on the shell advances playback and the spectrum by
//   the real time each update, so a 144 Hz display plays no faster than a 60 Hz one, and only
//   while playing or while the bars settle after a pause; a paused, settled player draws nothing
//   until the next input.
//   A --frames run instead advances a fixed 1/60 s per drawn frame and asks for a frame every
//   pass, so its state is the same on every machine. The spectrum is a pure function of the
//   track (its seed) and the position (library.cpp spectrumAt), scaled by the energy (rising
//   while playing, falling while paused) and the volume.
//
// Substitutions: the transport's animation is a short scale pulse on play/pause and a slide-in of
// the narrow views (wb::animate); there is no shuffle or repeat (they would do nothing in a
// simulation). The swipe between views is a PanRecognizer judged by distance (a SwipeRecognizer
// judges by speed, which a queued headless run cannot give reliably). The grid's cells show the
// album's title only (a GridView cell has one line of text); the artist and year are on the
// album's card. The --exit run makes the gestures with wb::TestDriver, in simulated time (no test
// hook of its own).
//
// Flags (the smoke tests run them under the offscreen video driver):
//   --narrow        open at 390 x 844 (the narrow layout) instead of 1440 x 900;
//   --now-playing   open on the Now Playing view;
//   --sweep         with --exit: instead of the gestures, resize across the threshold in steps
//                   (1440, 1100, 1079, 721, 720, 719, 500, 390, 719, 720, 1440 wide), checking
//                   the layout at each;
//   --frames <n>    with --exit, quit after n frames (default 360);
//   --exit          quit after the frames, then check the run. While it runs a wb::TestDriver works
//                   the player at even steps of the frames: the opening state (an album
//                   selected, a track playing part-way, no empty panel), pause and resume through
//                   the play button, then the start layout's tour, a resize across the threshold,
//                   the other layout's tour and a resize back, checking the layout mode and the
//                   fit after each. Narrow tour: a swipe to Album, a long press on a track and
//                   Add to queue from its menu (a toast), a swipe to Now Playing, a seek, a swipe
//                   back and the Library tab. Wide tour: a click on another album, a long press
//                   and Play next (a toast), a seek, the Now Playing view and back, the album's
//                   Play, next (the queued track) and previous, mute and like (a toast). The fit,
//                   at every check: every label and button as wide as its text, nothing outside
//                   the window, no horizontal scrolling, the table's columns as wide as their
//                   widest cell and the grid's titles inside their cells; narrow: the touch sizes.
//                   Afterwards: the theme parsed with no diagnostic, the playback is what a fresh
//                   replay from the last action gives (deterministic), the spectrum shows its
//                   levels, the toasts. A failed check prints "media-player-check-failed: <why>"
//                   and exits with 1.
// An unknown flag prints the usage and exits with 2.
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <SDL3/SDL_log.h>

#include <widgetbox/app.hpp>
#include <widgetbox/test_driver.hpp>

#include "player.hpp"

namespace {

using namespace media_player::gui;

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};


Options parseOptions(int argc, char* argv[]) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--narrow") {
            o.narrow = true;
        } else if (arg == "--now-playing") {
            o.nowPlaying = true;
        } else if (arg == "--sweep") {
            o.sweep = true;
        } else if (arg == "--exit") {
            o.exitAfter = true;
        } else if (arg == "--frames" && i + 1 < argc) {
            const std::string_view n = argv[++i];
            std::uint64_t v = 0;
            const auto [end, ec] = std::from_chars(n.data(), n.data() + n.size(), v);
            if (ec != std::errc{} || end != n.data() + n.size() || v == 0)
                throw UsageError("--frames takes a positive whole number");
            o.frames = v;
        } else {
            throw UsageError("unknown argument '" + std::string(arg) + "'");
        }
    }
    return o;
}



int run(const Options& o) {
    wb::App app{
        wb::AppOptions{.title = "Auralis - Media player (WidgetBox)", .size = o.narrow ? kNarrowSize : kWideSize,
                       .minSize = kMinSize}};
    std::string why;
    std::uint64_t frames = 0;
    {
        Player player(app, o);
        std::optional<wb::TestDriver> ui;  // only for the --exit run
        std::vector<Step> steps;
        if (o.exitAfter) steps = player.script(ui.emplace(app.window()));
        std::size_t next = 0;
        std::uint64_t seen = 0;
        for (;;) {
            // A --frames run draws every pass and advances per frame drawn (deterministic); a
            // normal run advances with real time and draws only while something moves.
            if (o.exitAfter) app.context().requestRedraw();
            if (!app.iterate(true)) break;
            const std::uint64_t f = app.frameCount();
            if (!o.exitAfter) continue;
            if (f != seen) {
                seen = f;
                player.frame(f);
            }
            // The steps at even intervals of the frames, the last one well before the end.
            if (next < steps.size() && f >= (next + 1) * o.frames / (steps.size() + 1)) {
                std::string failed;
                try {
                    failed = steps[next].run();
                } catch (const wb::TestDriverError& e) {  // something a user could not do
                    failed = e.what();
                }
                player.snapshot();
                if (!failed.empty()) {
                    why = steps[next].name + ": " + failed;
                    app.quit(0);
                }
                ++next;
            }
            if (f >= o.frames && next >= steps.size()) app.quit(0);
        }
        frames = app.frameCount();
        if (o.exitAfter) {
            player.frame(frames);  // a frame drawn by the last iteration, if any
            if (why.empty()) {
                if (frames < o.frames) why = "the app quit before its frames";
                else if (next < steps.size()) why = "the run ended before its steps";
                else why = player.checkEnd();
            }
        }
    }
    if (!o.exitAfter) return 0;
    if (!why.empty()) {
        SDL_Log("media-player-check-failed: %s", why.c_str());
        return 1;
    }
    SDL_Log("media-player-ready (%llu frames)", static_cast<unsigned long long>(frames));
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    Options o;
    try {
        o = parseOptions(argc, argv);
    } catch (const UsageError& e) {
        std::fprintf(stderr, "media_player: %s\n%s\n", e.what(), kUsage.data());
        return 2;
    }
    try {
        return run(o);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "media_player: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
        return 1;
    }
}