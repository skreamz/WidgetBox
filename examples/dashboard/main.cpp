// Dashboard: a live analytics dashboard for an invented product ("Pulseboard"), with fake data
// from a seeded generator (data.cpp) and charts painted by the example's own widgets
// (charts.cpp, on wb::Painter). Every name and number is made up.
//
// - A sidebar of sections (checkable Buttons in a ButtonGroup, Overview checked), a header with
//   the page title, a pulsing "live" marker and the time of the last update, a date-range
//   Dropdown and a light/dark theme toggle (Context::setTheme with a 0.3 s blend between the
//   example's two themes).
// - A grid of cards over a soft gradient with blurred colour blobs (Backdrop). The grid (a
//   wb::FlowGrid) reflows from 4 columns to 2 to 1 as the window narrows, live on resize, and
//   scrolls when it does not fit. A row of cards is as tall as its tallest card's content at its
//   width, so the cards grow with larger text.
//   - Four KPI cards: glass (a BackdropBlur layer effect over the blobs, translucent fill), each
//     with an animated wb::Counter, the change against the previous period and a sparkline. The
//     Revenue card is the highlighted one: a glow spread in the accent colour.
//   - Traffic: a line/area chart of this period against the previous one, with a y grid, axis
//     labels, a hover guide and per-point tooltips (Widget::tooltipAt); each new bucket slides in
//     from the right. The date range changes its buckets and labels.
//   - Traffic sources (a donut with its legend), Goals (three wb::ValueBars easing as the data
//     moves, the gain bar showing each step) and Revenue by channel (a bar chart), each with
//     hover highlights and tooltips.
//   - Recent events: a sortable TableView (sorted newest first; click a header to sort by
//     another column, Amount numerically), new rows arriving as the data ticks. Time, Event and
//     Amount fit their content and Account and Region share the rest; a stable scrollbar gutter
//     keeps Amount clear of the vertical scrollbar.
//   - Languages: a text field and a wrapped label with Hebrew, Arabic and Japanese, from small Noto
//     fonts built in (dashboard/fonts) and added with FontSystem::addFallbackFont, and with emoji
//     where the system has a font for them (wb::text::addSystemEmoji; not in an --exit run). A
//     switch mirrors the whole window (Context::setLayoutDirection), with its English texts; the
//     bars and the donut's legend reflect themselves (Widget::mirrored), and the time axis stays.
// - The data advances in fixed ticks of simulated time, 4 a second. In a normal run a repeating
//   wb::Timer on the app clock ticks it every 0.25 s of real time (drift-free, so a 144 Hz
//   display ticks no faster than a 60 Hz one), and frames are drawn only while something
//   changes or animates (counters and charts easing to a tick's values, the live marker's
//   blink); between ticks an idle window sleeps. A --frames run instead ticks once every 15
//   drawn frames and asks for a frame every pass, so its numbers are the same on every machine.
//
// The charts are drawn with Painter's shapes: the areas under the lines are fillArea in a vertical
// LinearGradient, the bars gradient-filled rounded rects, and the donut's segments strokeArc. Their
// text is Widget::drawTextAt, so it follows the theme's font and the font scale, and their margins
// are measured from that text (Widget::measureText), so they grow with it.
//
// The chart tooltip pinned by --tooltip is the traffic chart's tooltip content (a card with the
// bucket and both periods' values), shown above its data point with Window::showTooltip at a
// spot; each pass calls it again, which moves the card as the data slides without rebuilding it.
// The window shows one tooltip at a time, so while a hover tooltip shows (a bar's) the card
// waits, and it comes back when that one hides.
//
// Flags (the smoke tests run them under the offscreen video driver):
//   --light         open in the light theme;
//   --tooltip       after the first frame, pin a tooltip on a point of the traffic chart (the
//                   9th bucket before the newest), kept on it as the data moves;
//   --seed <n>      the data generator's seed (default 7);
//   --font-scale <n> the scale preset's font scale (ScalePreset::fontScale; default 1);
//   --frames <n>    with --exit, quit after n frames (default 240);
//   --exit          quit after the frames, then check the run. While it runs it resizes the
//                   window twice (to 2 columns, then 1) and back, checking the grid's column
//                   count at each, switches the theme and back with the header's button, and
//                   queues a mouse move over a bar. Afterwards: the card count, the chart series'
//                   lengths, the data ticks for the frames drawn and the same data as a fresh
//                   generator with the seed, the KPI counters' values, the event table's rows and
//                   its newest-first sort, the column count at the window's width, the hovered
//                   bar highlighted with its tooltip text, the pinned tooltip open (only) with
//                   --tooltip, the theme (light only with --light), the headings a screen reader
//                   finds (the page's title, then the cards'), typing in the Languages field
//                   and a font for every character of that card, and that every label shows
//                   its whole text and every card holds its content (checked at each width, so
//                   a --font-scale 1.5 run checks that the larger text fits). At each width it
//                   also turns that card's switch on and off: right to left every widget is on
//                   the other side and fits, and the first layout comes back. Then it starts
//                   the normal run's clock and, after a second of updates, checks that the data
//                   ticked on it and the header's "updated" label changed. A failed check
//                   prints "dashboard-check-failed: <why>" and exits with 1.
// An unknown flag prints the usage and exits with 2.
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/animation.hpp>
#include <widgetbox/app.hpp>
#include <widgetbox/button_group.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/effects.hpp>
#include <widgetbox/flow_grid.hpp>
#include <widgetbox/hud.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/popup.hpp>
#include <widgetbox/scale_preset.hpp>
#include <widgetbox/scroll_area.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/signal.hpp>
#include <widgetbox/table_view.hpp>
#include <widgetbox/test_driver.hpp>
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif
#include <widgetbox/text_field.hpp>
#include <widgetbox/theme.hpp>
#include <widgetbox/timer.hpp>
#include <widgetbox/widgets.hpp>

#include "charts.hpp"
#include "data.hpp"

// The fonts of examples/dashboard/fonts, built in (wb_embed_file in examples/CMakeLists.txt).
namespace dashboard {
extern const unsigned char noto_hebrew[], noto_arabic[], noto_japanese[];
extern const std::size_t noto_hebrew_size, noto_arabic_size, noto_japanese_size;
}  // namespace dashboard

namespace {

using dashboard::Metrics;

constexpr wb::Size kWindowSize{1440, 900};
// The narrowest layout: one column of cards beside the sidebar.
constexpr wb::Size kMinSize{720, 560};
constexpr std::string_view kUsage =
    "usage: widgetbox_dashboard [--light] [--tooltip] [--seed <n>] [--font-scale <n>] [--frames <n>] [--exit]";
// How far a widget may pass the room it needs or has before the --exit fit check fails (layout
// rounding).
constexpr float kFitSlack = 0.5f;
// --tooltip's bucket, counted back from the newest.
constexpr std::size_t kPinnedFromEnd = 9;
constexpr std::size_t kPinned = dashboard::kHistory - 1 - kPinnedFromEnd;
constexpr std::size_t kCards = 10;
// The bar the --exit run hovers (Social), at this fraction of its frames.
constexpr std::size_t kProbedBar = 2;
constexpr double kProbeAt = 0.9;
// The --exit run switches the theme at these fractions of its frames (and so ends in the theme
// it started in).
constexpr std::array<double, 2> kThemeSwitches{0.4, 0.6};
constexpr float kThemeBlendSeconds = 0.3f;
// A normal run's data ticks per second of real time (a --frames run: one per kFramesPerTick
// frames, the same rate at 60 fps), and the clock's interval.
constexpr std::uint64_t kTicksPerSecond = 4;
constexpr double kTickSeconds = 1.0 / static_cast<double>(kTicksPerSecond);
// The --exit run's clock check: the app-clock seconds of updates it waits for the label to change.
constexpr double kClockCheckSeconds = 1.0;
// The Languages card. The field: "hello" in Hebrew, Arabic and Japanese. The label: "Your weekly report is
// ready: 12 new charts (PDF). You can share it with the team straight from Pulseboard." in each.
constexpr std::string_view kGreeting =
    "\u05E9\u05DC\u05D5\u05DD \u00B7 \u0645\u0631\u062D\u0628\u0627 \u00B7 \u3053\u3093\u306B\u3061\u306F";
constexpr std::array<std::string_view, 3> kReport{
    "\u05D4\u05D3\u05D5\u05D7 \u05D4\u05E9\u05D1\u05D5\u05E2\u05D9 \u05E9\u05DC\u05DA "
    "\u05DE\u05D5\u05DB\u05DF: 12 \u05EA\u05E8\u05E9\u05D9\u05DE\u05D9\u05DD \u05D7\u05D3\u05E9\u05D9\u05DD "
    "(PDF). \u05D0\u05E4\u05E9\u05E8 \u05DC\u05E9\u05EA\u05E3 \u05D0\u05D5\u05EA\u05D5 \u05E2\u05DD "
    "\u05D4\u05E6\u05D5\u05D5\u05EA \u05D9\u05E9\u05D9\u05E8\u05D5\u05EA \u05DE-Pulseboard.",
    "\u062A\u0642\u0631\u064A\u0631\u0643 \u0627\u0644\u0623\u0633\u0628\u0648\u0639\u064A "
    "\u062C\u0627\u0647\u0632: 12 \u0645\u062E\u0637\u0637\u064B\u0627 \u062C\u062F\u064A\u062F\u064B\u0627 "
    "(PDF). \u064A\u0645\u0643\u0646\u0643 \u0645\u0634\u0627\u0631\u0643\u062A\u0647 \u0645\u0639 "
    "\u0641\u0631\u064A\u0642\u0643 \u0645\u0628\u0627\u0634\u0631\u0629\u064B \u0645\u0646 Pulseboard.",
    "\u4ECA\u9031\u306E\u30EC\u30DD\u30FC\u30C8\u304C\u3067\u304D\u307E\u3057\u305F\u3002"
    "\u65B0\u3057\u3044\u30B0\u30E9\u30D5\u306F12\u500B\u3067\u3059\uFF08PDF\uFF09\u3002"
    "Pulseboard\u304B\u3089\u30C1\u30FC\u30E0\u306B"
    "\u305D\u306E\u307E\u307E\u5171\u6709\u3067\u304D\u307E\u3059\u3002"};
// What the --exit run types after the greeting: "thank you" in Hebrew, Arabic and Japanese.
constexpr std::array<std::string_view, 3> kThanks{" \u05EA\u05D5\u05D3\u05D4", " \u0634\u0643\u0631\u064B\u0627",
                                                  " \u3042\u308A\u304C\u3068\u3046"};
// The sections of the sidebar (the first is the page shown).
constexpr std::array<std::string_view, 6> kSections{"Overview", "Audience", "Revenue", "Campaigns", "Reports",
                                                    "Settings"};

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Options {
    bool light = false, tooltip = false, exitAfter = false;
    std::uint64_t seed = 7, frames = 240;
    float fontScale = 1;
};

std::uint64_t parseNumber(std::string_view flag, std::string_view n, bool positive) {
    std::uint64_t v = 0;
    const auto [end, ec] = std::from_chars(n.data(), n.data() + n.size(), v);
    if (ec != std::errc{} || end != n.data() + n.size() || (positive && v == 0))
        throw UsageError(std::string(flag) + (positive ? " takes a positive whole number" : " takes a whole number"));
    return v;
}

// A positive number (a decimal fraction allowed), within ScalePreset's font scale range [0.5, 4].
float parseFontScale(std::string_view n) {
    const std::string text(n);
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (text.empty() || end != text.c_str() + text.size() || !(v >= 0.5 && v <= 4))
        throw UsageError("--font-scale takes a number from 0.5 to 4");
    return static_cast<float>(v);
}

Options parseOptions(int argc, char* argv[]) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--light")
            o.light = true;
        else if (arg == "--tooltip")
            o.tooltip = true;
        else if (arg == "--exit")
            o.exitAfter = true;
        else if (arg == "--seed" && i + 1 < argc)
            o.seed = parseNumber(arg, argv[++i], false);
        else if (arg == "--font-scale" && i + 1 < argc)
            o.fontScale = parseFontScale(argv[++i]);
        else if (arg == "--frames" && i + 1 < argc)
            o.frames = parseNumber(arg, argv[++i], true);
        else
            throw UsageError("unknown argument '" + std::string(arg) + "'");
    }
    return o;
}

// The example's two themes: the built-in tokens with an indigo accent and deep navy (dark) or
// cool grey (light) surfaces, and the dashboard's own rules (cards, glass, the sidebar, the
// type scale, the goal bars, the pinned tooltip).
std::shared_ptr<const wb::Theme> makeTheme(bool light) {
    wb::ThemeTokens k = light ? wb::themes::lightTokens() : wb::themes::darkTokens();
    auto& p = k.palette;
    if (light) {
        p.background = wb::Color::fromHex(0xF3F5FBFF);
        p.surface = wb::Color::fromHex(0xFFFFFFFF);
        p.surfaceRaised = wb::Color::fromHex(0xF6F7FBFF);
        p.border = wb::Color::fromHex(0xE3E6F0FF);
        p.text = wb::Color::fromHex(0x1A1F36FF);
        p.textMuted = wb::Color::fromHex(0x6B7290FF);
        p.primary = wb::Color::fromHex(0x5B4BEAFF);
        p.focusRing = wb::Color::fromHex(0x8C7FF2FF);
        p.success = wb::Color::fromHex(0x0E9F6EFF);
        p.danger = wb::Color::fromHex(0xE0435EFF);
    } else {
        p.background = wb::Color::fromHex(0x0D1124FF);
        p.surface = wb::Color::fromHex(0x161B30FF);
        p.surfaceRaised = wb::Color::fromHex(0x1F2540FF);
        p.border = wb::Color::fromHex(0x283050FF);
        p.text = wb::Color::fromHex(0xE8EBF5FF);
        p.textMuted = wb::Color::fromHex(0x8E95B2FF);
        p.primary = wb::Color::fromHex(0x8174FFFF);
        p.focusRing = wb::Color::fromHex(0xA79EFFFF);
        p.success = wb::Color::fromHex(0x34D399FF);
        p.danger = wb::Color::fromHex(0xFB7185FF);
    }
    const std::shared_ptr<wb::Theme> t = wb::themes::fromTokens(k);
    const wb::Color clear{0, 0, 0, 0};
    const wb::Shadow cardShadow{.offset = {0, 10}, .blur = 28,
                                .color = light ? wb::Color{40, 50, 110, 26} : wb::Color{0, 0, 0, 90}};
    t->rule({"Panel", "card"}, {.background = p.surface, .border = p.border, .borderWidth = 1.f, .radius = 16.f,
                                .padding = wb::Insets{18, 16, 18, 16}, .shadow = cardShadow});
    // Glass: a translucent fill over the backdrop blur the code sets (Dashboard::applyEffects).
    wb::Color glass = p.surface, glassEdge = light ? wb::Color{255, 255, 255, 230} : wb::Color{255, 255, 255, 26};
    glass.a = static_cast<std::uint8_t>(light ? 170 : 140);
    t->rule({"Panel", "glass"}, {.background = glass, .border = glassEdge, .borderWidth = 1.f, .radius = 16.f,
                                 .padding = wb::Insets{18, 14, 18, 12}, .shadow = cardShadow});
    wb::Color side = p.surface;
    side.a = static_cast<std::uint8_t>(light ? 215 : 200);
    t->rule({"Panel", "sidebar"}, {.background = side, .border = p.border, .borderWidth = 0.f, .radius = 0.f,
                                   .padding = wb::Insets{16, 20, 16, 18}});
    // Sidebar entries: flat until hovered; the selected one tinted with the accent.
    wb::Color hover = p.text, selected = p.primary;
    hover.a = 14;
    selected.a = static_cast<std::uint8_t>(light ? 28 : 46);
    t->rule({"Button", "nav"}, {.background = clear, .foreground = p.textMuted, .border = clear, .borderWidth = 0.f,
                                .radius = 10.f, .padding = wb::Insets{14, 10, 14, 10}, .clearShadow = true});
    t->rule({"Button", "nav", wb::WidgetState::Hovered}, {.background = hover, .foreground = p.text});
    t->rule({"Button", "nav", wb::WidgetState::Pressed}, {.background = selected});
    // The current section: a checked Button of the sidebar's ButtonGroup. The built-in
    // Button:checked tint and border give way to the accent wash.
    t->rule({"Button", "nav", wb::WidgetState::Checked},
            {.background = selected, .foreground = light ? p.primary : p.text, .border = clear,
             .backgroundMix = wb::ColorMix{selected, 0.f}});
    t->rule({"Button", "nav", wb::WidgetState::Checked | wb::WidgetState::Hovered}, {.background = selected});
    t->rule({"Button", "nav", wb::WidgetState::Checked | wb::WidgetState::Pressed}, {.background = selected});
    t->rule({"Button", "pill"}, {.radius = 18.f, .padding = wb::Insets{14, 7, 14, 7}});
    // The type scale.
    t->rule({"Label", "brand"}, {.foreground = p.text, .fontSize = 18.f});
    t->rule({"Label", "h1"}, {.foreground = p.text, .fontSize = 26.f});
    t->rule({"Label", "card-title"}, {.foreground = p.text, .fontSize = 15.f});
    t->rule({"Label", "muted"}, {.foreground = p.textMuted, .fontSize = 12.f});
    t->rule({"Label", "section"}, {.foreground = p.textMuted, .padding = wb::Insets{14, 14, 0, 4}, .fontSize = 11.f});
    t->rule({"Label", "kpi-name"}, {.foreground = p.textMuted, .fontSize = 13.f});
    t->rule({"Label", "prose"}, {.lineHeight = 1.5f});
    t->rule({"Label", "strong"}, {.foreground = p.text, .fontSize = 13.f});
    t->rule({"Counter", "strong"}, {.foreground = p.text, .fontSize = 13.f});
    t->rule({"Counter", "delta-up"}, {.foreground = p.success, .fontSize = 12.f});
    t->rule({"Counter", "delta-down"}, {.foreground = p.danger, .fontSize = 12.f});
    t->rule({"Counter", "kpi"}, {.foreground = p.text, .fontSize = 30.f});
    // The goal bars: a track and a fill per goal in the chart colours (gain: a lighter step).
    const dashboard::ChartColors cc = dashboard::chartColors(*t);
    for (std::size_t i = 0; i < dashboard::kGoals; ++i) {
        const std::string tag = "goal-" + std::to_string(i);
        const wb::Color fill = cc.series[i == 0 ? 0 : i == 1 ? 1 : 2];
        t->rule({"ValueBar", tag}, {.background = cc.track, .radius = 4.f});
        t->rule({"ValueBar", tag, {}, "fill"}, {.background = fill, .radius = 4.f});
        t->rule({"ValueBar", tag, {}, "gain"}, {.background = wb::lerp(fill, wb::Color{255, 255, 255, 255}, 0.45f),
                                               .radius = 4.f});
    }
    // The window's tooltips (the charts' hover tips and the pinned card): a raised card.
    t->rule({"Tooltip"}, {.background = p.surfaceRaised, .foreground = p.text, .border = p.border,
                          .borderWidth = 1.f, .radius = 10.f, .padding = wb::Insets{12, 9, 12, 10},
                          .shadow = wb::Shadow{.offset = {0, 6}, .blur = 18,
                                               .color = wb::Color{0, 0, 0, light ? std::uint8_t{40} : std::uint8_t{120}}}});
    // The table sits on the card: no fill of its own.
    t->rule({"TableView"}, {.background = clear});
    t->rule({"TableBody"}, {.background = clear});
    return t;
}

// The event table's rows: a copy of the generator's events, newest first, kept in step by sync()
// with row signals (so a sorted view re-sorts and keeps its place).
class EventsModel final : public wb::ListModel {
public:
    std::size_t rowCount() const override { return rows_.size(); }
    std::string text(std::size_t row, std::size_t column) const override {
        if (row >= rows_.size()) return {};
        const dashboard::Event& e = rows_[row];
        switch (column) {
        case 0: return dashboard::clockText(e.seconds);
        case 1: return std::string(Metrics::eventKind(e.kind));
        case 2: return std::string(Metrics::accountName(e.account));
        case 3: return std::string(Metrics::regionName(e.region));
        case 4: return e.cents != 0 ? dashboard::money(e.cents) : std::string("\xE2\x80\x94");
        default: return {};
        }
    }
    // Takes the events newer than its newest row, then drops the rows past kMaxEvents.
    void sync(const std::deque<dashboard::Event>& events) {
        const std::uint64_t newest = rows_.empty() ? 0 : rows_.front().id;
        std::size_t fresh = 0;
        while (fresh < events.size() && events[fresh].id > newest) ++fresh;
        if (fresh > 0) {
            rows_.insert(rows_.begin(), events.begin(), events.begin() + static_cast<std::ptrdiff_t>(fresh));
            rowsInserted.emit(0, fresh);
        }
        if (rows_.size() > dashboard::kMaxEvents) {
            const std::size_t extra = rows_.size() - dashboard::kMaxEvents;
            rows_.resize(dashboard::kMaxEvents);
            rowsRemoved.emit(dashboard::kMaxEvents, extra);
        }
    }
    const std::vector<dashboard::Event>& rows() const { return rows_; }

private:
    std::vector<dashboard::Event> rows_;
};

// The whole window. Built after the App and destroyed before it; connections to `this` go first.
class Dashboard {
public:
    Dashboard(wb::App& app, const Options& o);
    ~Dashboard() { conns_.clear(); }
    Dashboard(const Dashboard&) = delete;
    Dashboard& operator=(const Dashboard&) = delete;

    // A --frames run, after each drawn frame: ticks the data up to the frame count's ticks.
    void frame(std::uint64_t frameCount) { advanceTo(frameCount / dashboard::kFramesPerTick); }
    // After the first frame (the charts have their size): the --tooltip pin.
    void afterFirstFrame();
    // Each pass: keeps the pinned tooltip on its point and its text current.
    void keepTooltip();
    int columns() const { return grid_->columns(); }
    // Every label shows its whole text and every card holds its content (empty when right).
    // Lays out first what changed since the last frame (a data tick's new texts).
    std::string checkFit();
    // The --exit run's hover: the mouse goes over the bar chart's kProbedBar.
    void hoverProbe();
    // The --exit run's theme switches: a click of the header's theme button.
    void clickThemeButton() { wb::TestDriver(win_).click(*themeButton_); }
    // The --exit checks: empty when the run is right, else why not.
    std::string check(std::uint64_t frames);
    // The Languages card, worked as a user would: what is typed in each script goes in at the end, and every
    // character shown there has a font (empty when right).
    std::string checkLanguages();
    // The headings that a screen reader finds, in order: the page's title, then each card's.
    std::string checkHeadings() const;
    // The Languages card's switch, on and off again as a user would: right to left every widget is on the other
    // side of the window and the time axis still runs to the right, everything fits, and the way back gives the
    // first layout again (empty when right).
    std::string checkMirrored();
    // The --tooltip card: shown, its text current, above its point (empty when right).
    std::string checkCard() const;
    // A normal run's clock: one data tick every kTickSeconds of the app clock (Context::time).
    // The --exit run starts it after its frame-driven checks, for its clock check.
    void startClock();
    // The header's "updated" label and the data's tick count, for the --exit clock check.
    const std::string& updatedText() const { return updated_->text(); }
    std::uint64_t ticks() const { return metrics_.ticks(); }

private:
    void buildSidebar(wb::Widget& page);
    void buildHeader(wb::Widget& content);
    void buildCards();
    // A card spanning `span` of the grid's (up to 4) columns. `titleOut` gets its title's label.
    wb::Panel& addCard(std::string_view title, std::string_view subtitle, int span, std::string_view tag = "card",
                       wb::Label** titleOut = nullptr);
    void buildKpi(std::size_t i);
    // The pinned card: the traffic chart's tooltip content (--tooltip), and its three lines'
    // texts for the pinned bucket.
    std::unique_ptr<wb::Widget> makeCard();
    std::array<std::string, 3> cardTexts() const;
    void selectSection(std::size_t i);
    void setLight(bool light);
    void applyEffects();
    // Shows the generator's current values in every card (`shifted`: the traffic chart moved
    // one bucket on since the last call).
    void refresh(bool shifted);
    // Ticks the data up to `ticks` ticks in all, then shows it.
    void advanceTo(std::uint64_t ticks);

    wb::Context& ctx_;
    wb::Window& win_;
    const Options opts_;
#if WB_SDL3_HAS_TEXT
    wb::text::FontSystem& fonts_;  // the one wb::App installed
#endif
    std::shared_ptr<const wb::Theme> dark_ = makeTheme(false), light_ = makeTheme(true);
    bool light_on_ = false;
    Metrics metrics_;
    std::uint64_t lastShifts_ = 0;
    dashboard::Dot* live_ = nullptr;

    std::vector<wb::Button*> nav_;
    wb::ButtonGroup navGroup_;  // the sidebar's sections: the current one checked
    wb::Label *title_ = nullptr, *updated_ = nullptr;
    wb::Button* themeButton_ = nullptr;
    wb::Dropdown* range_ = nullptr;
    wb::FlowGrid* grid_ = nullptr;
    std::vector<wb::Panel*> cards_;
    struct KpiCard {
        wb::Panel* card = nullptr;
        wb::Counter* counter = nullptr;
        wb::Counter* delta = nullptr;  // the change in percent, one decimal
        dashboard::Sparkline* spark = nullptr;
    };
    std::array<KpiCard, dashboard::kKpis> kpis_{};
    dashboard::LineChart* traffic_ = nullptr;
    wb::Label* trafficSubtitle_ = nullptr;
    dashboard::DonutChart* donut_ = nullptr;
    dashboard::BarChart* bars_ = nullptr;
    struct GoalRow {
        wb::ValueBar* bar = nullptr;
        wb::Counter* percent = nullptr;
        wb::Label* detail = nullptr;
    };
    std::array<GoalRow, dashboard::kGoals> goals_{};
    std::shared_ptr<EventsModel> events_ = std::make_shared<EventsModel>();
    wb::TableView* table_ = nullptr;
    // The Languages card's. Without an emoji font (addSystemEmoji) its texts have no emoji.
    bool emoji_ = false;
    wb::TextField* greeting_ = nullptr;
    wb::Label* report_ = nullptr;
    // The pinned card while the window's tooltip shows it (null otherwise), and its lines.
    wb::Column* card_ = nullptr;
    wb::Label *tipTitle_ = nullptr, *tipCurrent_ = nullptr, *tipPrevious_ = nullptr;
    wb::ScopedConnection cardGone_;
    // Whether the window's tooltip shows the card now (Window::tooltipAnchor is the chart).
    bool cardShown() const;
    std::vector<wb::ScopedConnection> conns_;
    // The clock (startClock). Last, so it is destroyed before everything its tick touches.
    wb::Timer clock_{ctx_};
};

Dashboard::Dashboard(wb::App& app, const Options& o)
    : ctx_(app.context()), win_(app.window()), opts_(o),
#if WB_SDL3_HAS_TEXT
      fonts_(*wb::text::installed(ctx_)),
#endif
      metrics_(o.seed) {
    light_on_ = o.light;
    ctx_.setTheme(light_on_ ? light_ : dark_);
#if WB_SDL3_HAS_TEXT
    // Inter has none of these letters. The Japanese font is a small part of Noto Sans JP, with kana and the
    // kanji that the card shows: typing others needs the whole font.
    fonts_.addFallbackFont(std::as_bytes(std::span(dashboard::noto_hebrew, dashboard::noto_hebrew_size)));
    fonts_.addFallbackFont(std::as_bytes(std::span(dashboard::noto_arabic, dashboard::noto_arabic_size)));
    fonts_.addFallbackFont(std::as_bytes(std::span(dashboard::noto_japanese, dashboard::noto_japanese_size)));
    // The --exit run looks the same on every machine, so it leaves the system's font out.
    emoji_ = !o.exitAfter && wb::text::addSystemEmoji(fonts_);
#endif
    if (o.fontScale != 1) {
        wb::ScalePreset preset = ctx_.scalePreset();
        preset.fontScale = o.fontScale;
        ctx_.setScalePreset(preset);
    }
    auto& page = win_.root().add<dashboard::Backdrop>();
    buildSidebar(page);
    auto& content = page.add<wb::Column>();
    content.layout().stretch = 1;
    content.setPadding({20, 18, 20, 0}).setSpacing(10);
    buildHeader(content);
    auto& scroll = content.add<wb::ScrollArea>();
    scroll.setAccessibleName("Dashboard cards");
    scroll.layout().stretch = 1;
    scroll.layout().preferred.h = 0;  // what the header leaves, never the cards' height
    grid_ = &scroll.add<wb::FlowGrid>();
    // 4 columns at the default width (from a window about 1330 wide), 2 from about 800 wide, 1 at
    // the narrowest (never 3, so the wide cards pair up).
    grid_->setMinColumnWidth(250).setColumnLimits(1, 4).setColumnStep(2).setSpacing(16);
    // Room for the cards' shadows and the highlighted card's glow inside the scroll clip.
    grid_->layout().margin = {12, 10, 12, 16};
    buildCards();
    if (opts_.tooltip) traffic_->setTooltipContent([this] { return makeCard(); });
    applyEffects();
    refresh(false);
    if (!opts_.exitAfter) startClock();
}

void Dashboard::buildSidebar(wb::Widget& page) {
    auto& side = page.add<wb::Panel>();
    side.setTag("sidebar");
    side.setSpacing(4);
    side.layout().preferred.w = 220;
    side.layout().minSize.w = 220;
    auto& brand = side.add<wb::Row>();
    brand.setSpacing(10).setPadding({6, 2, 0, 18});
    brand.layout().crossAlign = wb::Align::Start;
    auto& logo = brand.add<dashboard::Dot>(0, 14);
    logo.layout().crossAlign = wb::Align::Center;
    brand.add<wb::Label>("Pulseboard").setTag("brand");
    side.add<wb::Label>("WORKSPACE").setTag("section");
    for (std::size_t i = 0; i < kSections.size(); ++i) {
        if (i == 4) side.add<wb::Label>("MORE").setTag("section");
        auto& b = side.add<wb::Button>(std::string(kSections[i]));
        b.setTag("nav");
        navGroup_.add(b);
        b.onClick([this, i] { selectSection(i); });
        nav_.push_back(&b);
    }
    side.add<wb::Spacer>().layout().stretch = 1;
    auto& plan = side.add<wb::Label>("Demo workspace \xC2\xB7 sample data");
    plan.setTag("muted");
    plan.setWrap(true);
    selectSection(0);
}

void Dashboard::buildHeader(wb::Widget& content) {
    // The titles at the left and the controls at the right, or the controls below the titles
    // when the two do not fit side by side (a narrow window, larger text).
    auto& header = content.add<wb::FlowGrid>();
    // Columns as wide as the wider of the two needs (a min column width of 0).
    header.setMinColumnWidth(0).setColumnLimits(1, 2).setSpacing(12);
    header.layout().margin = {12, 0, 12, 4};
    auto& titles = header.add<wb::Column>();
    titles.setSpacing(4);
    titles.layout().crossAlign = wb::Align::Start;
    title_ = &titles.add<wb::Label>("Overview");
    title_->setTag("h1");
    title_->setAccessibleHeading(1);
    auto& status = titles.add<wb::Row>();
    status.setSpacing(8);
    auto& live = status.add<dashboard::Dot>(-1, 8);
    live.layout().crossAlign = wb::Align::Center;
    live_ = &live;  // blinks once a second, as the data ticks (advanceTo)
    updated_ = &status.add<wb::Label>("");
    updated_->setTag("muted");
    auto& controls = header.add<wb::Row>();
    controls.setSpacing(12);
    controls.layout().crossAlign = wb::Align::End;
    std::vector<std::string> ranges;
    for (const std::string_view r : dashboard::kRanges) ranges.emplace_back(r);
    range_ = &controls.add<wb::Dropdown>(std::move(ranges));
    range_->setSelected(0);
    range_->setAccessibleName("Date range");
    range_->setTooltip("Date range of the traffic chart");
    range_->layout().preferred.w = 170;
    range_->layout().crossAlign = wb::Align::Center;
    conns_.emplace_back(range_->changed.connect([this](std::size_t i) {
        metrics_.setRange(i);
        trafficSubtitle_->setText("Visitors per bucket \xC2\xB7 " + std::string(dashboard::kRanges[i]));
        refresh(false);
    }));
    themeButton_ = &controls.add<wb::Button>("");
    themeButton_->setTag("pill");
    themeButton_->setAccessibleName("Switch between the light and dark theme");
    themeButton_->layout().crossAlign = wb::Align::Center;
    themeButton_->onClick([this] { setLight(!light_on_); });
    themeButton_->setText(light_on_ ? "Dark theme" : "Light theme");
}

wb::Panel& Dashboard::addCard(std::string_view title, std::string_view subtitle, int span, std::string_view tag,
                              wb::Label** titleOut) {
    auto& card = grid_->add<wb::Panel>();
    card.setTag(std::string(tag));
    card.setSpacing(10);
    card.layout().gridColumnSpan = span;
    cards_.push_back(&card);
    if (!title.empty()) {
        auto& head = card.add<wb::Column>();
        head.setSpacing(3);
        auto& label = head.add<wb::Label>(std::string(title));
        label.setTag("card-title");
        label.setAccessibleHeading(2);
        if (titleOut) *titleOut = &label;
        if (!subtitle.empty()) head.add<wb::Label>(std::string(subtitle)).setTag("muted");
    }
    return card;
}

void Dashboard::buildKpi(std::size_t i) {
    const dashboard::Kpi& k = metrics_.kpis()[i];
    KpiCard& c = kpis_[i];
    c.card = &addCard({}, {}, 1, "glass");
    c.card->setSpacing(4);
    auto& name = c.card->add<wb::Label>(std::string(k.name));
    name.setTag("kpi-name");
    c.counter = &c.card->add<wb::Counter>(k.value);
    c.counter->setTag("kpi");
    c.counter->setGrouping(true).setReserveDigits(6).setSeconds(0.18f);  // done well within a data tick (0.25 s)
    if (!k.prefix.empty()) c.counter->setPrefix(std::string(k.prefix));
    c.counter->setLabel(std::string(k.name));
    c.counter->layout().crossAlign = wb::Align::Start;
    auto& row = c.card->add<wb::Row>();
    row.setSpacing(6);
    c.delta = &row.add<wb::Counter>();
    c.delta->setDecimals(1).setSuffix("%");
    c.delta->layout().minContent = true;
    // What the change leaves, on a second line when larger text needs it.
    auto& since = row.add<wb::Label>("vs previous period");
    since.setTag("muted");
    since.setWrap(true);
    since.layout().minContent = true;
    c.spark = &c.card->add<dashboard::Sparkline>(static_cast<int>(i % 5));
    c.spark->setAccessibleName(std::string(k.name) + " trend");
    c.spark->layout().stretch = 1;
}

void Dashboard::buildCards() {
    for (std::size_t i = 0; i < dashboard::kKpis; ++i) buildKpi(i);

    wb::Panel& traffic = addCard({}, {}, 2);
    {
        // The title with the legend at the right; the titles take what the legend leaves (the
        // stretch pushes the legend right) and wrap when they need more.
        auto& head = traffic.add<wb::Row>();
        head.setSpacing(14);
        auto& titles = head.add<wb::Column>();
        titles.setSpacing(3);
        titles.layout().minContent = true;
        titles.layout().stretch = 1;
        auto& title = titles.add<wb::Label>("Traffic");
        title.setTag("card-title");
        title.setAccessibleHeading(2);
        trafficSubtitle_ = &titles.add<wb::Label>("Visitors per bucket \xC2\xB7 " + std::string(dashboard::kRanges[0]));
        trafficSubtitle_->setTag("muted");
        trafficSubtitle_->setWrap(true);
        for (const auto& [series, text] : {std::pair{0, "This period"}, std::pair{1, "Previous period"}}) {
            auto& item = head.add<wb::Row>();
            item.setSpacing(6);
            item.layout().crossAlign = wb::Align::Start;
            item.layout().minContent = true;
            item.add<dashboard::Dot>(series, 8).layout().crossAlign = wb::Align::Center;
            item.add<wb::Label>(text).setTag("muted");
        }
    }
    traffic_ = &traffic.add<dashboard::LineChart>();
    traffic_->setAccessibleName("Traffic chart");
    traffic_->layout().stretch = 1;
    traffic_->setLayoutDirection(wb::LayoutDirection::LeftToRight);  // time runs to the right in every layout
    traffic_->setLabels([this](std::size_t i) { return metrics_.axisLabel(i); },
                        [this](std::size_t i) { return metrics_.pointLabel(i); });

    wb::Panel& sources = addCard("Traffic sources", "Share of visits", 1);
    donut_ = &sources.add<dashboard::DonutChart>();
    donut_->setAccessibleName("Traffic sources chart");
    donut_->layout().stretch = 1;

    wb::Panel& goals = addCard("Goals", "Quarter to date", 1);
    goals.setSpacing(8);
    for (std::size_t i = 0; i < dashboard::kGoals; ++i) {
        GoalRow& g = goals_[i];
        auto& top = goals.add<wb::Row>();
        top.setSpacing(8);
        if (i > 0) top.layout().margin = {0, 8, 0, 0};
        // The name takes what the percentage leaves (the stretch pushes the percentage right),
        // on two lines when larger text needs it.
        auto& name = top.add<wb::Label>(std::string(metrics_.goals()[i].name));
        name.setTag("strong");
        name.setWrap(true);
        name.layout().minContent = true;
        name.layout().stretch = 1;
        g.percent = &top.add<wb::Counter>();
        g.percent->layout().minContent = true;
        g.percent->setTag("strong");
        g.percent->setSuffix("%");
        g.bar = &goals.add<wb::ValueBar>();
        g.bar->setTag("goal-" + std::to_string(i));
        g.bar->setRange(0, 1).setValueImmediate(static_cast<float>(metrics_.goals()[i].fraction()));
        g.bar->setTiming(0.15f, 0.04f, 0.16f);  // settles within a data tick
        g.bar->setLabel(std::string(metrics_.goals()[i].name));
        g.bar->layout().preferred.h = 8;
        g.detail = &goals.add<wb::Label>("");
        g.detail->setTag("muted");
    }

    wb::Panel& channels = addCard("Revenue by channel", "This period, in dollars", 2);
    bars_ = &channels.add<dashboard::BarChart>();
    bars_->setAccessibleName("Revenue by channel chart");
    bars_->layout().stretch = 1;

    wb::Label* recentTitle = nullptr;
    wb::Panel& recent = addCard("Recent events", "Live \xC2\xB7 click a column to sort", 2, "card", &recentTitle);
    table_ = &recent.add<wb::TableView>();
    const auto byId = [m = events_](std::size_t a, std::size_t b) { return m->rows()[a].id < m->rows()[b].id; };
    const auto byAmount = [m = events_](std::size_t a, std::size_t b) {
        return m->rows()[a].cents < m->rows()[b].cents;
    };
    table_->setColumns({
        {.title = "Time", .less = byId, .sizing = wb::ColumnSizing::FitContent, .id = "time"},
        {.title = "Event", .sizing = wb::ColumnSizing::FitContent, .id = "event"},
        {.title = "Account", .sizing = wb::ColumnSizing::Stretch, .id = "account"},
        {.title = "Region", .sizing = wb::ColumnSizing::Stretch, .id = "region"},
        {.title = "Amount", .align = wb::Align::End, .less = byAmount, .sizing = wb::ColumnSizing::FitContent,
         .id = "amount"},
    });
    table_->setScrollbarGutter(wb::ScrollbarGutter::Stable);
    events_->sync(metrics_.events());
    table_->setModel(events_);
    table_->setSort(table_->columnIndex("time").value(), wb::SortOrder::Descending);
    table_->body().setLabeledBy(recentTitle);  // the body is the table's accessibility node
    // A table has no height of its own (it scrolls): it asks for room for six rows at the
    // current font scale, and fills the card when its row of cards is taller.
    table_->setVisibleRows(6);
    table_->layout().stretch = 1;

    // The field and the label side by side, or the label below where the card is narrow.
    auto& languages = addCard("Languages", "Hebrew, Arabic and Japanese", 4).add<wb::FlowGrid>();
    languages.setMinColumnWidth(250).setColumnLimits(1, 2).setSpacing(16);
    auto& greeting = languages.add<wb::Column>();
    greeting.setSpacing(12);
    greeting_ = &greeting.add<wb::TextField>();
    greeting_->setText(std::string(kGreeting) + (emoji_ ? " \U0001F44B" : ""));  // a waving hand
    greeting_->setAccessibleName("Greeting");
    // Mirrors the whole window at once. An app sets the direction with the language it shows
    // (wb::languageDirection); here the texts stay English.
    auto& rightToLeft = greeting.add<wb::Switch>("Right-to-left layout");
    rightToLeft.layout().crossAlign = wb::Align::Start;
    rightToLeft.onToggle([this](bool on) {
        ctx_.setLayoutDirection(on ? wb::LayoutDirection::RightToLeft : wb::LayoutDirection::LeftToRight);
    });
    std::string report;
    for (const std::string_view text : kReport) {
        if (!report.empty()) report += '\n';
        report += text;
        if (emoji_) report += " \U0001F4CA";  // a bar chart
    }
    report_ = &languages.add<wb::Label>(std::move(report));
    report_->setTag("prose");
    report_->setWrap(true);
}

std::array<std::string, 3> Dashboard::cardTexts() const {
    return {metrics_.pointLabel(kPinned),
            "This period  " + dashboard::grouped(std::llround(metrics_.current()[kPinned])),
            "Previous  " + dashboard::grouped(std::llround(metrics_.previous()[kPinned]))};
}

std::unique_ptr<wb::Widget> Dashboard::makeCard() {
    auto card = std::make_unique<wb::Column>();
    card->setSpacing(5);
    const std::array<std::string, 3> texts = cardTexts();
    tipTitle_ = &card->add<wb::Label>(texts[0]);
    tipTitle_->setTag("muted");
    for (int series : {0, 1}) {
        auto& row = card->add<wb::Row>();
        row.setSpacing(8);
        row.add<dashboard::Dot>(series, 8).layout().crossAlign = wb::Align::Center;
        wb::Label*& line = series == 0 ? tipCurrent_ : tipPrevious_;
        line = &row.add<wb::Label>(texts[static_cast<std::size_t>(series) + 1]);
        line->setTag("strong");
    }
    card_ = card.get();
    cardGone_ = card->destroyed.connect([this] {
        card_ = nullptr;
        tipTitle_ = tipCurrent_ = tipPrevious_ = nullptr;
    });
    return card;
}

bool Dashboard::cardShown() const {
    return card_ && win_.tooltipAnchor() == traffic_ && card_->parent() && card_->parent()->visible();
}

void Dashboard::selectSection(std::size_t i) {
    nav_[i]->setChecked(true);
    if (title_) title_->setText(std::string(kSections[i]));
}

void Dashboard::setLight(bool light) {
    light_on_ = light;
    ctx_.setTheme(light ? light_ : dark_, kThemeBlendSeconds);
    themeButton_->setText(light ? "Dark theme" : "Light theme");
    applyEffects();
}

void Dashboard::applyEffects() {
    // Glass KPI cards blur the gradient and blobs behind them; the Revenue card also glows in the
    // accent colour.
    const wb::Color accent = (light_on_ ? light_ : dark_)->tokens().palette.primary;
    for (std::size_t i = 0; i < kpis_.size(); ++i) {
        wb::Effects fx{.backdrop = wb::BackdropBlur{.radius = 18, .tint = {0, 0, 0, 0}, .cornerRadius = 16}};
        if (i == 0) {
            wb::Color glow = accent;
            glow.a = static_cast<std::uint8_t>(light_on_ ? 150 : 210);
            fx.spread = wb::SpreadEffect{.kind = wb::SpreadKind::Glow, .color = glow, .radius = 14, .strength = 0.8f};
        }
        kpis_[i].card->setEffects(fx);
    }
}

void Dashboard::refresh(bool shifted) {
    for (std::size_t i = 0; i < dashboard::kKpis; ++i) {
        const dashboard::Kpi& k = metrics_.kpis()[i];
        KpiCard& c = kpis_[i];
        c.counter->setValue(k.value);
        const double d = k.deltaPercent();
        c.delta->setPrefix(d >= 0 ? "\xE2\x96\xB2 +" : "\xE2\x96\xBC ");  // the Counter writes the '-'
        c.delta->setNumberImmediate(d);
        c.delta->setTag(d >= 0 ? "delta-up" : "delta-down");
        c.spark->setData(k.spark);
    }
    traffic_->setData(metrics_.current(), metrics_.previous(), shifted);

    std::vector<std::string> names;
    for (std::size_t i = 0; i < dashboard::kSources; ++i) names.emplace_back(Metrics::sourceName(i));
    donut_->setSegments(std::move(names), metrics_.sources());
    names.clear();
    for (std::size_t i = 0; i < dashboard::kChannels; ++i) names.emplace_back(Metrics::channelName(i));
    bars_->setBars(std::move(names), metrics_.channels());

    for (std::size_t i = 0; i < dashboard::kGoals; ++i) {
        const dashboard::Goal& g = metrics_.goals()[i];
        GoalRow& row = goals_[i];
        const auto f = static_cast<float>(g.fraction());
        if (row.bar->value() != f) row.bar->setValue(f);
        row.percent->setNumberImmediate(g.fraction() * 100);
        const std::string detail = i == 0 ? "$" + dashboard::grouped(std::llround(g.value)) + " of $" +
                                                dashboard::grouped(std::llround(g.target))
                                          : dashboard::grouped(std::llround(g.value)) + " of " +
                                                dashboard::grouped(std::llround(g.target));
        row.detail->setText(detail);
    }
    events_->sync(metrics_.events());
    const std::string updated = "Live \xC2\xB7 updated " + dashboard::clockText(metrics_.clock());
    updated_->setText(updated);
}

void Dashboard::advanceTo(std::uint64_t ticks) {
    if (metrics_.ticks() >= ticks) return;
    const std::uint64_t before = metrics_.ticks();
    while (metrics_.ticks() < ticks) metrics_.tick();
    const std::uint64_t shifts = metrics_.ticks() / dashboard::kTicksPerBucket;
    refresh(shifts != lastShifts_);
    lastShifts_ = shifts;
    // The live marker blinks once a second (every kTicksPerSecond ticks): a short animation, not
    // an endless one, so the window can sleep between ticks.
    if (before / kTicksPerSecond != ticks / kTicksPerSecond)
        wb::animate(*live_).duration(0.12f).fade(1, 0.3f).repeat(1).yoyo();
}

void Dashboard::startClock() {
    clock_.startRepeating(kTickSeconds, [this] { advanceTo(metrics_.ticks() + 1); });
}

void Dashboard::afterFirstFrame() {
    if (!opts_.tooltip) return;
    traffic_->setPinned(kPinned);
    keepTooltip();
}

void Dashboard::keepTooltip() {
    if (!opts_.tooltip) return;
    const wb::Rect r = traffic_->pointRect(kPinned);
    if (r.empty()) return;
    // The window shows one tooltip: while a hover tooltip (a bar's, say) shows, the card waits,
    // and comes back on the first pass after that tooltip hides.
    if (win_.tooltipAnchor() && !cardShown()) return;
    // Above the point and its ring, 10 clear of it. Shows the card (the factory builds it), opens
    // it again if it closed (its point scrolled out of view at a narrow width, say), moves it
    // when the point moved, and changes nothing when it did not.
    constexpr float kClear = 6;  // with the tooltip's own 4 gap
    win_.showTooltip(*traffic_, {r.x, r.y - kClear, r.w, r.h + 2 * kClear}, wb::TooltipSide::Above);
    if (!card_) return;
    const std::array<std::string, 3> texts = cardTexts();
    tipTitle_->setText(texts[0]);
    tipCurrent_->setText(texts[1]);
    tipPrevious_->setText(texts[2]);
}

std::string Dashboard::checkCard() const {
    if (!cardShown()) return "--tooltip: the pinned tooltip is not open";
    const std::string want = "This period  " + dashboard::grouped(std::llround(metrics_.current()[kPinned]));
    if (tipCurrent_->text() != want) return "--tooltip: the tooltip shows '" + tipCurrent_->text() + "'";
    const wb::Rect box = card_->parent()->bounds(), point = traffic_->pointRect(kPinned);
    if (box.y + box.h > point.y + 1 || box.x > point.x + point.w || box.x + box.w < point.x)
        return "--tooltip: the tooltip is not above its point";
    return {};
}

void Dashboard::hoverProbe() {
    wb::TestDriver ui(win_);
    // Larger text makes the cards taller, so the chart may be below the fold: a hover of the chart
    // scrolls to it, and its bar is a point in it.
    ui.hover(*bars_);
    ui.hover(bars_->barCentre(kProbedBar));
}

std::string Dashboard::checkFit() {
    ctx_.update(0);
    constexpr float kInf = std::numeric_limits<float>::infinity();
    const auto inside = [](wb::Rect inner, wb::Rect outer) {
        return inner.x >= outer.x - kFitSlack && inner.y >= outer.y - kFitSlack &&
               inner.x + inner.w <= outer.x + outer.w + kFitSlack && inner.y + inner.h <= outer.y + outer.h + kFitSlack;
    };
    const auto size = [](wb::Size s) {
        return std::to_string(static_cast<int>(std::ceil(s.w))) + "x" + std::to_string(static_cast<int>(std::ceil(s.h)));
    };
    // Every visible label (and counter) shows its whole text: measured at the width it was
    // given, it needs no more than its bounds.
    std::string why;
    const auto labels = [&](const auto& self, wb::Widget& w) -> void {
        if (!why.empty() || !w.visible()) return;
        const auto* label = dynamic_cast<const wb::Label*>(&w);
        if (label || dynamic_cast<const wb::Counter*>(&w)) {
            const wb::Rect b = w.bounds();
            const wb::Size need = w.measureCached({b.w, kInf});
            if (need.w > b.w + kFitSlack || need.h > b.h + kFitSlack)
                why = (label ? "the label '" + label->text() + "'" : std::string("a counter")) + " needs " + size(need) +
                      " but has " + size({b.w, b.h});
        }
        for (const auto& c : w.children()) self(self, *c);
    };
    labels(labels, win_.root());
    if (!why.empty()) return why;
    // Every card holds its content: measured at its width it is no taller than it is, and its
    // widgets are inside it (a scroll area's content scrolls, so only the area itself counts).
    for (std::size_t i = 0; i < cards_.size(); ++i) {
        wb::Panel& card = *cards_[i];
        const wb::Rect b = card.bounds();
        const wb::Size need = card.measureCached({b.w, kInf});
        if (need.h > b.h + kFitSlack)
            return "card " + std::to_string(i) + " needs " + size(need) + " but has " + size({b.w, b.h});
        const auto within = [&](const auto& self, const wb::Widget& w) -> void {
            if (!why.empty() || !w.visible()) return;
            if (!inside(w.bounds(), b))
                why = "a " + std::string(w.typeName()) + " leaves card " + std::to_string(i);
            if (dynamic_cast<const wb::ScrollArea*>(&w)) return;
            for (const auto& c : w.children()) self(self, *c);
        };
        for (const auto& c : card.children()) within(within, *c);
        if (!why.empty()) return why;
    }
    return {};
}

std::string Dashboard::check(std::uint64_t frames) {
    if (cards_.size() != kCards || grid_->children().size() != kCards)
        return std::to_string(grid_->children().size()) + " cards, not " + std::to_string(kCards);
    for (const KpiCard& k : kpis_)
        if (k.spark->pointCount() != dashboard::kSparkPoints) return "a sparkline does not have its points";
    if (traffic_->pointCount() != dashboard::kHistory || traffic_->previousCount() != dashboard::kHistory)
        return "the traffic chart has " + std::to_string(traffic_->pointCount()) + " and " +
               std::to_string(traffic_->previousCount()) + " points, not " + std::to_string(dashboard::kHistory);
    if (bars_->barCount() != dashboard::kChannels) return "the bar chart does not have its bars";
    if (donut_->segmentCount() != dashboard::kSources) return "the donut does not have its segments";

    // The data: one tick per kFramesPerTick frames drawn, and the same values as a fresh
    // generator with the seed (simulated time, not wall time).
    const std::uint64_t ticks = frames / dashboard::kFramesPerTick;
    if (metrics_.ticks() != ticks)
        return "the data ticked " + std::to_string(metrics_.ticks()) + " times, not " + std::to_string(ticks);
    Metrics replay(opts_.seed);
    for (std::uint64_t i = 0; i < ticks; ++i) replay.tick();
    for (std::size_t i = 0; i < dashboard::kKpis; ++i) {
        if (replay.kpis()[i].value != metrics_.kpis()[i].value) return "the data is not deterministic for the seed";
        if (kpis_[i].counter->value() != metrics_.kpis()[i].value)
            return std::string(metrics_.kpis()[i].name) + "'s counter does not show its value";
    }
    if (replay.events().size() != metrics_.events().size() ||
        (!replay.events().empty() && replay.events().front().id != metrics_.events().front().id) ||
        replay.current() != metrics_.current())
        return "the data is not deterministic for the seed";

    // The table: every event the generator holds, newest first.
    const std::size_t rows = metrics_.events().size();
    if (events_->rowCount() != rows || table_->body().count() != rows)
        return "the event table shows " + std::to_string(table_->body().count()) + " rows, not " +
               std::to_string(rows);
    if (rows < dashboard::kOpeningEvents) return "the event table lost its opening rows";
    if (table_->sortColumn() != table_->columnIndex("time") || table_->sortOrder() != wb::SortOrder::Descending)
        return "the event table is not sorted by time, newest first";
    for (std::size_t i = 0; i + 1 < rows; ++i) {
        const std::optional<wb::ItemKey> a = table_->body().keyOfIndex(i), b = table_->body().keyOfIndex(i + 1);
        if (!a || !b || *a >= rows || *b >= rows) return "the event table's view order has a hole";
        if (events_->rows()[*a].id <= events_->rows()[*b].id) return "the event table's rows are not newest first";
    }

    if (win_.size().w == kWindowSize.w) {
        if (grid_->columns() != 4)
            return "the grid has " + std::to_string(grid_->columns()) + " columns at the default width, not 4";
        // At the default size the table's columns fit its content viewport (no horizontal
        // scrollbar, Amount clear of the vertical one in its gutter).
        float columns = 0;
        for (std::size_t i = 0; i < table_->columnCount(); ++i) columns += table_->displayedColumnWidth(i);
        const float room = table_->body().contentViewportSize().w;
        if (columns > room + kFitSlack)
            return "the event table's columns are " + std::to_string(static_cast<int>(columns)) + " wide, more than its " +
                   std::to_string(static_cast<int>(room)) + " of room";
        // Every x-axis label of the traffic chart is inside the chart.
        const wb::Rect b = traffic_->bounds(), labels = traffic_->labelExtent();
        if (labels.empty() || labels.x < b.x || labels.x + labels.w > b.x + b.w + 0.5f)
            return "a traffic chart axis label leaves the chart";
    }

    // The hover the run queued: the bar is highlighted and its tooltip names it with its value.
    if (bars_->hovered() != std::optional<std::size_t>(kProbedBar)) return "the hovered bar is not highlighted";
    const std::optional<wb::TooltipSpot> spot = bars_->tooltipAt(bars_->barCentre(kProbedBar));
    if (!spot || !spot->text.starts_with(std::string(Metrics::channelName(kProbedBar)) + ": $"))
        return "the hovered bar's tooltip is '" + (spot ? spot->text : std::string()) + "'";

    if (opts_.tooltip) {
        // The card, unless the probed bar's hover tooltip has the window's one tooltip now (the
        // card was checked before the probe, checkCard).
        if (win_.tooltipAnchor() != bars_)
            if (std::string why = checkCard(); !why.empty()) return why;
    } else if (cardShown()) {
        return "the pinned tooltip is open without --tooltip";
    }
    const wb::Theme* want = (opts_.light ? light_ : dark_).get();
    if (&ctx_.theme() != want || ctx_.theme().tokens().isLight != opts_.light)
        return opts_.light ? "--light: the theme is not the light one" : "the theme is not the dark one";
    if (ctx_.scalePreset().fontScale != opts_.fontScale)
        return "the font scale is not " + std::to_string(opts_.fontScale);
    if (std::string wrong = checkHeadings(); !wrong.empty()) return wrong;
    if (std::string wrong = checkLanguages(); !wrong.empty()) return wrong;
    if (std::string wrong = checkFit(); !wrong.empty()) return wrong;
    return checkMirrored();
}

std::string Dashboard::checkHeadings() const {
    constexpr std::array<std::string_view, 7> kWant{"1 Overview",           "2 Traffic",       "2 Traffic sources", "2 Goals",
                                                    "2 Revenue by channel", "2 Recent events", "2 Languages"};
    std::vector<std::string> found;
    const auto walk = [&](const auto& self, const wb::Widget& w) -> void {
        if (!w.visible()) return;
        wb::AccessInfo info;
        w.describeAccessibilityInto(info);
        if (info.role == wb::AccessRole::Heading) found.push_back(std::to_string(info.level) + " " + info.name);
        for (const auto& c : w.children()) self(self, *c);
    };
    walk(walk, win_.root());
    if (std::equal(found.begin(), found.end(), kWant.begin(), kWant.end())) return {};
    std::string why = "a screen reader finds " + std::to_string(found.size()) + " headings, not " +
                      std::to_string(kWant.size()) + ":";
    for (const std::string& f : found) why += " '" + f + "'";
    return why;
}

std::string Dashboard::checkLanguages() {
    wb::TestDriver ui(win_);
    ui.click(ui.find("Greeting"));
    ui.key(wb::Key::End);
    std::string want = greeting_->text();
    for (const std::string_view thanks : kThanks) {
        ui.type(thanks);
        want += thanks;
    }
    if (greeting_->text() != want) return "the greeting reads '" + greeting_->text() + "', not '" + want + "'";
#if WB_SDL3_HAS_TEXT
    std::istringstream lines(greeting_->text() + "\n" + report_->text());
    for (std::string line; std::getline(lines, line);)
        for (const wb::text::ShapedGlyph& g : fonts_.shapeLine(line, {}, 14, 1))
            if (g.glyph == 0) return "no font has the character at byte " + std::to_string(g.cluster) + " of '" + line + "'";
#endif
    return {};
}

std::string Dashboard::checkMirrored() {
    wb::TestDriver ui(win_);
    const auto places = [this] {
        std::vector<std::pair<std::string, wb::Rect>> out;
        const auto walk = [&](const auto& self, const wb::Widget& w) -> void {
            if (!w.visible()) return;
            out.emplace_back(w.typeName(), w.bounds());
            for (const auto& c : w.children()) self(self, *c);
        };
        walk(walk, win_.root());
        return out;
    };
    const auto close = [](wb::Rect a, wb::Rect b) {
        return std::fabs(a.x - b.x) <= kFitSlack && std::fabs(a.y - b.y) <= kFitSlack &&
               std::fabs(a.w - b.w) <= kFitSlack && std::fabs(a.h - b.h) <= kFitSlack;
    };
    wb::Widget& sidebar = *nav_.front()->parent();
    const wb::TestTarget turn = ui.find("Right-to-left layout", wb::AccessRole::Switch);
    // The cards scrolled the same way before both looks: past the charts, then to the switch.
    ui.hover(*traffic_);
    ui.hover(turn);
    const auto before = places();
    const wb::Vec2 bar = bars_->barCentre(kProbedBar);
    const float width = win_.root().bounds().w, point = traffic_->pointRect(kPinned).x - traffic_->bounds().x;

    ui.click(turn);
    if (ctx_.layoutDirection() != wb::LayoutDirection::RightToLeft) return "the switch did not turn the layout";
    if (sidebar.bounds().x + sidebar.bounds().w != width) return "right to left the sidebar is not at the right edge";
    const auto turned = places();
    if (turned.size() != before.size()) return "right to left there are other widgets";
    for (std::size_t i = 0; i < before.size(); ++i) {
        wb::Rect want = before[i].second;
        want.x = width - want.x - want.w;
        if (!close(turned[i].second, want))
            return "right to left a " + before[i].first + " is at x " + std::to_string(turned[i].second.x) + ", not " +
                   std::to_string(want.x);
    }
    if (std::string why = checkFit(); !why.empty()) return "right to left " + why;
    if (std::fabs(bars_->barCentre(kProbedBar).x - (width - bar.x)) > kFitSlack)
        return "right to left the bars do not start at the right";
    if (std::fabs(traffic_->pointRect(kPinned).x - traffic_->bounds().x - point) > kFitSlack)
        return "right to left the traffic chart's time does not run to the right";
    ui.hover(*traffic_);  // what is out of view is not painted
    ctx_.paintWindow(win_);
    if (!traffic_->axisLabelsClear()) return "right to left the traffic chart's y labels are over its plot";
    ui.hover(*donut_);
    ctx_.paintWindow(win_);
    const wb::Rect ring = donut_->bounds(), legend = donut_->legendExtent();
    if (legend.empty() || legend.x < ring.x - kFitSlack || legend.x + legend.w > ring.x + ring.w + kFitSlack)
        return "right to left the donut's legend leaves the chart";

    ui.click(turn);
    const auto after = places();
    if (ctx_.layoutDirection() != wb::LayoutDirection::LeftToRight || after.size() != before.size())
        return "the switch did not turn the layout back";
    for (std::size_t i = 0; i < before.size(); ++i)
        if (after[i].second != before[i].second) return "back left to right a " + before[i].first + " is not where it was";
    ui.hover(*kpis_.front().card);  // the cards' top is in view again, as the rest of the run has it
    return {};
}

// The --exit run's resizes: at a fraction of the frames, the window's width and the columns the
// grid must then have (checked just before the next step).
struct ResizeStep {
    double at;
    float width;
    int columns;
};
constexpr std::array<ResizeStep, 3> kResizes{{{0.25, 1100, 2}, {0.5, 720, 1}, {0.75, kWindowSize.w, 4}}};

void resizeWindow(wb::App& app, float width) { app.window().setWindowSize({width, kWindowSize.h}); }

int run(const Options& o) {
    wb::App app{wb::AppOptions{.title = "Pulseboard - Dashboard (WidgetBox)", .size = kWindowSize, .minSize = kMinSize}};
    std::string why;
    std::uint64_t frames = 0;
    {
        Dashboard d(app, o);
        bool shown = false;
        std::uint64_t seen = 0;
        std::size_t nextResize = 0;
        bool probed = false;
        std::size_t nextSwitch = 0;
        // The --exit run's clock check, once its frames are checked: the app-clock time it
        // started (negative before), and the label and tick count then.
        double clockFrom = -1;
        std::string clockLabel;
        std::uint64_t clockTicks = 0;
        bool clockChecked = false;
        for (;;) {
            // A --frames run draws every pass and ticks its data per frame drawn (deterministic);
            // a normal run, and the --exit run's clock check, tick on the clock and draw only
            // what changes.
            const bool framesDone = clockFrom >= 0;
            if (o.exitAfter && !framesDone) app.context().requestRedraw();
            if (!app.iterate(true)) break;
            const std::uint64_t f = app.frameCount();
            if (framesDone) {
                if (clockChecked || app.context().time() - clockFrom < kClockCheckSeconds) continue;
                clockChecked = true;
                if (d.ticks() == clockTicks)
                    why = "the clock did not tick the data in a second of updates";
                else if (d.updatedText() == clockLabel)
                    why = "the updated label still reads \"" + clockLabel + "\" after the clock ticked";
                app.quit(0);
                continue;
            }
            if (o.exitAfter && f != seen) {
                seen = f;
                d.frame(f);
            }
            if (!shown && f >= 1) {
                shown = true;
                d.afterFirstFrame();
            }
            d.keepTooltip();
            if (o.exitAfter && nextResize < kResizes.size() &&
                static_cast<double>(f) >= kResizes[nextResize].at * static_cast<double>(o.frames)) {
                // The previous step's width has been laid out for a while: check its columns and
                // that everything fits.
                if (nextResize > 0 && why.empty()) {
                    const std::string at = "at width " + std::to_string(static_cast<int>(kResizes[nextResize - 1].width));
                    if (d.columns() != kResizes[nextResize - 1].columns)
                        why = at + " the grid has " + std::to_string(d.columns()) + " columns, not " +
                              std::to_string(kResizes[nextResize - 1].columns);
                    else if (std::string fit = d.checkFit(); !fit.empty())
                        why = at + " " + fit;
                    else if (std::string turned = d.checkMirrored(); !turned.empty())
                        why = at + " " + turned;
                }
                resizeWindow(app, kResizes[nextResize].width);
                ++nextResize;
            }
            if (o.exitAfter && nextSwitch < kThemeSwitches.size() &&
                static_cast<double>(f) >= kThemeSwitches[nextSwitch] * static_cast<double>(o.frames)) {
                ++nextSwitch;
                d.clickThemeButton();
            }
            if (o.exitAfter && !probed && static_cast<double>(f) >= kProbeAt * static_cast<double>(o.frames)) {
                probed = true;
                // The card before the probe's hover tooltip may take the window's one tooltip.
                if (o.tooltip && why.empty()) why = d.checkCard();
                d.hoverProbe();
            }
            if (o.exitAfter && f >= o.frames) {
                frames = f;
                if (why.empty()) {
                    if (nextResize < kResizes.size() || nextSwitch < kThemeSwitches.size() || !probed)
                        why = "the run ended before its resizes, theme switches and hover";
                    else
                        why = d.check(frames);
                }
                if (!why.empty()) {
                    app.quit(0);
                    continue;
                }
                clockLabel = d.updatedText();
                clockTicks = d.ticks();
                clockFrom = app.context().time();
                d.startClock();
            }
        }
        if (o.exitAfter && why.empty()) {
            if (frames < o.frames)
                why = "the app quit before its frames";
            else if (!clockChecked)
                why = "the app quit before its clock check";
        }
    }
    if (!o.exitAfter) return 0;
    if (!why.empty()) {
        SDL_Log("dashboard-check-failed: %s", why.c_str());
        return 1;
    }
    SDL_Log("dashboard-ready (%llu frames)", static_cast<unsigned long long>(frames));
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    Options o;
    try {
        o = parseOptions(argc, argv);
    } catch (const UsageError& e) {
        std::fprintf(stderr, "dashboard: %s\n%s\n", e.what(), kUsage.data());
        return 2;
    }
    try {
        return run(o);
    } catch (const wb::TestDriverError& e) {  // something a user could not do
        std::fprintf(stderr, "dashboard smoke: %s\n", e.what());
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "dashboard: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
        return 1;
    }
}
