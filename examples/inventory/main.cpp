// Inventory: a fantasy RPG character and inventory screen, fully skinned, for an invented hero
// (items.cpp: a fixed table of made-up items, the bag and equipment rules, the stats; art.cpp:
// every image drawn in code at startup, no image files). Nothing here comes from a real game.
// main.cpp holds the options and the loop; screen.cpp builds the window and keeps it in step;
// smoke.cpp holds the --exit runs; widgets.cpp the example's own widgets.
//
// - The window: a header (the hero, the gold), then three framed panels: the character sheet
//   (ValueBars for health, mana and experience, the four attributes as bars, the combat
//   figures), the paper-doll (ten equipment slots around a figure: an empty one shows an outline
//   of what it takes) and the bag (category tabs, a search field, a sort list, 48 cells and the
//   salvage bin), and a bar of button prompts at the bottom (ButtonPrompts built from the
//   commands, so they show keycaps for the keyboard and the pad's buttons once a pad is used).
//   Below kCompactBelow (1300 units) of window width the sheet moves under the doll, in one
//   scrolled column; the bag's grid (a FlowGrid) fits as many whole columns as its width takes
//   (4 to 8), centred with equal margins clear of its scrollbar, and scrolls when the window is
//   short. The sheet and the doll keep a gutter for their scrollbars.
// - Moving items: drag and drop between bag cells (a swap; equal stacks merge), onto an
//   equipment slot (only what fits it is accepted: the preview reads "refused" elsewhere), from a
//   slot back to the bag, and onto the bin (salvaged for its gold, the Counter counts up, and the
//   item dissolves in the bin). The rules live in items.cpp (Inventory): rings go in either ring
//   slot, a two-handed staff or bow sends the off-hand item to the bag (and an off-hand item a
//   two-hander), and a move that has no room is refused whole. Double click, right click, Enter,
//   Space or the pad's A wears a bag item (or uses a supply, or takes off a worn item); Delete or
//   X salvages; R or Y sorts by the next key; Q and E or LB and RB step the category tabs; the
//   arrows and the D-pad move between slots (spatial navigation).
// - Tabs and search filter by dimming: what does not match fades, loses its glow and turns grey,
//   but keeps its cell, so a drag always means the cell under the pointer. Sorting is an action
//   that reorders the bag (free cells last).
// - The tooltip is the slots' item card (Widget::setTooltipContent, shown by the window below
//   the slot): the item's name in its rarity's colour, its kind and slot, its level and power,
//   each stat with the change against what is worn where it would go (green gains, red losses,
//   a stat it would lose listed at 0), what it is compared with, its flavour line, its salvage
//   value and the prompts for what A and X do to it. The window shows it on the pointer's hover
//   and on keyboard or pad focus (Window::setTooltipOnFocus), whichever came last, after the
//   tooltip delay; it hides during a drag, and an inventory change rebuilds it in place
//   (Window::refreshTooltip; a slot left empty has none). A single
//   click only focuses a slot (Widget::setActivateOnClick(false)); Enter, Space and A act.
// - Skin: inventory.wbtheme, read in place with hot reload (WIDGETBOX_THEME_DIR overrides the
//   folder): nine-slice panels, slot frames per rarity with hover and selected states, tabs,
//   fields, bars tinted per meter, the tooltip card and a focus ring, all generated textures
//   named "inv/<name>" through a TextureResolver (as the skin gallery does). Rare, epic and
//   legendary slots glow in their colour (theme effects); epic and legendary icons keep a faint
//   glint, and a shine sweeps over an icon where an item lands.
// - Time: in a normal run an onTick handler on the root column advances the shines and the
//   bin's dissolve by the real time each update, and only while one runs, so an idle window
//   draws nothing. A --frames run advances them a fixed 1/60 s per drawn frame instead, so its
//   state is the same on every machine. (The ValueBars' and the Counter's own easing follow the Context's clock.)
//
// Substitutions: the pad has no free "pick up and place" cursor (A wears, uses or takes off, X
// salvages: the moves a pad player needs most); free placement is the pointer's drag and drop.
// The bin's effect is
// the library's Dissolve, the shine its Shine with the band's position driven by the example.
//
// Flags (the smoke tests run them under the offscreen video driver):
//   --tooltip       after the first frame, focus the legendary sword in the bag (Widget::focus)
//                   and show its tooltip (Window::showTooltip), compared with the worn sword;
//   --pad           after the first frame, switch the input family to Xbox (the prompts show the
//                   pad's buttons) and rest the pad's cursor on an epic axe (its tooltip shown);
//   --sweep         with --exit: resize through a list of sizes (1440 down to 960 wide and back),
//                   checking the layout at each;
//   --frames <n>    with --exit, quit after n frames (default 600);
//   --exit          quit after the frames, then check the run. While it runs a wb::TestDriver
//                   plays at even steps of the frames, and the state is checked after each: the
//                   opening state (the bag 41 of 48 full with every rarity, nine slots worn, no
//                   tooltip unless a flag asks, the bag not scrolling at the default size). Without
//                   a flag: a drag from the bag to the main hand (a swap, the sheet follows, the item
//                   shines), the helm dragged back to the bag, a ring dragged to the bin (the gold,
//                   the dissolve), the keyboard (a click focuses without acting, the arrows move,
//                   Enter wears a ring), the pad (the D-pad, A twice, X salvages; the prompts switch
//                   to the pad), the tabs (a click, RB, LB), the search (typed text, Backspace),
//                   sorting (Y, then the sort list by the keyboard), a potion used by a right
//                   click and one by a double click, the tooltip by hovering (its comparison) and a resize to a compact
//                   window and back. --pad: the D-pad, an item carried and put back (no
//                   tooltip meanwhile), A, RB and Y. --tooltip and --pad also check
//                   a compact window. The fit, at every check: every label, button prompt, sort
//                   list and counter as wide as its text, every tab whole, nothing outside the
//                   window, no horizontal scrolling, the bag's margins even and clear of its
//                   scrollbar, no empty band under a panel's content, the tooltip clear of its slot
//                   and inside the window. Afterwards: the theme parsed with no diagnostic, no item
//                   lost or copied, the effects ended on the frames' clock, the sheet and the slots
//                   showing the inventory. A failed check prints "inventory-check-failed: <why>" and
//                   exits with 1.
// An unknown flag prints the usage and exits with 2.
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL_log.h>

#include <widgetbox/context.hpp>
#include <widgetbox/test_driver.hpp>

#include "screen.hpp"

namespace {

using namespace inventory::gui;

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

Options parseOptions(int argc, char* argv[]) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--tooltip") {
            o.tooltip = true;
        } else if (arg == "--pad") {
            o.pad = true;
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
    wb::App app{wb::AppOptions{.title = "Seren Ashvale - Inventory (WidgetBox)", .size = kWindowSize, .minSize = kMinSize}};
    std::string why;
    std::uint64_t frames = 0;
    {
        Screen screen(app, o);
        std::optional<wb::TestDriver> ui;  // only for the --exit run
        std::vector<Step> steps;
        if (o.exitAfter) steps = screen.script(ui.emplace(app.window()));
        std::size_t next = 0;
        std::uint64_t seen = 0;
        bool flagged = false;
        for (;;) {
            // A --frames run draws every pass and advances per frame drawn (deterministic); a
            // normal run advances with real time and draws only while something moves.
            if (o.exitAfter) app.context().requestRedraw();
            if (!app.iterate(true)) break;
            const std::uint64_t f = app.frameCount();
            if (!flagged && f >= 1) {
                flagged = true;
                screen.applyFlags();
            }
            if (!o.exitAfter) continue;
            if (f != seen) {
                seen = f;
                screen.frame(f);
            }
            // The steps at even intervals of the frames, the last one well before the end.
            if (next < steps.size() && f >= (next + 1) * o.frames / (steps.size() + 1)) {
                std::string failed;
                try {
                    failed = steps[next].run();
                } catch (const wb::TestDriverError& e) {  // something a player could not do
                    failed = e.what();
                }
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
            screen.frame(frames);
            if (why.empty()) {
                if (frames < o.frames) why = "the app quit before its frames";
                else if (next < steps.size()) why = "the run ended before its steps";
                else why = screen.checkEnd();
            }
        }
    }
    if (!o.exitAfter) return 0;
    if (!why.empty()) {
        SDL_Log("inventory-check-failed: %s", why.c_str());
        return 1;
    }
    SDL_Log("inventory-ready (%llu frames)", static_cast<unsigned long long>(frames));
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    Options o;
    try {
        o = parseOptions(argc, argv);
    } catch (const UsageError& e) {
        std::fprintf(stderr, "inventory: %s\n%s\n", e.what(), kUsage.data());
        return 2;
    }
    try {
        return run(o);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "inventory: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
        return 1;
    }
}
