// The media player's --exit run (see main.cpp's header): queued input at even steps of the
// frames, a resize across the layout threshold and back, and the checks after each step and at
// the end. State checks only, never pixels.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <widgetbox/context.hpp>
#include <widgetbox/scroll_area.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/theme.hpp>

#include "player.hpp"

namespace media_player::gui {

namespace {

// The width a table column's text needs: its title and every row of the album inside the header
// section's padding, as FitContent measures; for the title column, room for the playing mark on
// every row (stricter than FitContent: no title may be cut wherever the mark shows).
float textNeed(const wb::TableView& table, const wb::ListModel& model, std::size_t column) {
    const wb::Style section = table.resolveStyle("TableHeader", table.header().tag(), {}, "section");
    const wb::Style row = table.resolveStyle("TableRow", "", {});
    float w = table.measureText(table.column(column).title, {.style = &section}).w;
    const std::size_t modelColumn = table.column(column).modelColumn;
    for (std::size_t r = 0; r < model.rowCount(); ++r) {
        float cw = table.measureText(model.text(r, modelColumn), {.style = &row}).w;
        if (modelColumn == TracksModel::kTitle) cw += wb::ItemView::kIconSize + 6;
        w = std::max(w, cw);
    }
    return w + section.padding.left + section.padding.right;
}

}  // namespace

// --- The --exit run ------------------------------------------------------------------------

void Player::pointer(wb::PointerAction a, wb::Vec2 p, wb::PointerType type, double dt) {
    // Queued positions are platform logical units: layout units times the UI zoom.
    const float s = ctx_.userScale();
    wb::PointerEvent e{.action = a, .type = type, .pos = {p.x * s, p.y * s}};
    e.pointerId = type == wb::PointerType::Touch ? 1 : 0;
    ctx_.queueEvent(win_.id(), e);
    ctx_.update(dt);
}

void Player::click(wb::Vec2 p) {
    pointer(wb::PointerAction::Down, p, wb::PointerType::Mouse);
    pointer(wb::PointerAction::Up, p, wb::PointerType::Mouse);
}

void Player::settle() {
    // Context time only (playback follows the frames): lets a view's slide-in finish, so the
    // widgets are where their bounds say before a click.
    ctx_.update(0.3);
}

void Player::clickSlider(const wb::Slider& s, float fraction) {
    settle();
    // The thumb's centre spans the content box inset by 8 on each side.
    const wb::Rect c = s.bounds().inset(s.style().padding);
    click({c.x + 8 + fraction * (c.w - 16), c.y + c.h * 0.5f});
}

void Player::longPress(wb::Vec2 p) {
    pointer(wb::PointerAction::Down, p, wb::PointerType::Touch);
    // Held still past the long-press time: the touch hold opens the context menu.
    ctx_.update(ctx_.gestureSettings().longPressSeconds + 0.15);
    pointer(wb::PointerAction::Up, p, wb::PointerType::Touch);
}

void Player::swipe(float dx) {
    const wb::Rect r = host_->bounds();
    wb::Vec2 at{r.x + r.w * 0.5f - dx * 0.5f, r.y + r.h * 0.4f};
    pointer(wb::PointerAction::Down, at, wb::PointerType::Touch, 0.016);
    for (int i = 0; i < 8; ++i) {
        at.x += dx / 8;
        pointer(wb::PointerAction::Move, at, wb::PointerType::Touch, 0.016);
    }
    pointer(wb::PointerAction::Up, at, wb::PointerType::Touch, 0.016);
}

void Player::resizeWindow(wb::Size s) { win_.setWindowSize(s); }

const wb::ViewItem* Player::itemAt(const wb::ItemView& view, std::size_t index) const {
    for (const auto& c : view.children())
        if (const auto* item = dynamic_cast<const wb::ViewItem*>(c.get());
            item && item->visible() && item->index() == index)
            return item;
    return nullptr;
}

wb::MenuItem* Player::menuItem(std::string_view text) const {
    std::vector<wb::Widget*> stack{trackMenu_};
    while (!stack.empty()) {
        wb::Widget* w = stack.back();
        stack.pop_back();
        if (auto* item = dynamic_cast<wb::MenuItem*>(w); item && item->text() == text) return item;
        for (const auto& c : w->children()) stack.push_back(c.get());
    }
    return nullptr;
}

std::string Player::checkOpening() const {
    const LayoutMode start = opts_.narrow ? LayoutMode::Narrow : LayoutMode::Wide;
    if (mode_ != start) return std::string("opened in the ") + mp::layoutName(mode_) + " layout";
    if (page_ != (opts_.nowPlaying ? Page::NowPlaying : Page::Library)) return "opened on the wrong view";
    if (grid_->count() != mp::kAlbums) return "the grid shows " + std::to_string(grid_->count()) + " albums";
    if (!grid_->selection().contains(kOpeningAlbum) || shownAlbum_ != kOpeningAlbum)
        return "the opening album is not selected";
    if (table_->body().count() != library_[kOpeningAlbum].tracks.size()) return "the table does not list the album";
    const TrackRef opening{kOpeningAlbum, kOpeningTrack};
    if (!(playback_.current() == opening) || !playback_.playing()) return "the opening track is not playing";
    const double start_pos = kOpeningFraction * library_[kOpeningAlbum].tracks[kOpeningTrack].seconds;
    if (!(playback_.position() > start_pos)) return "playback did not move on from the opening position";
    const std::string& title = library_[kOpeningAlbum].tracks[kOpeningTrack].title;
    if (npTitle_->text() != title || barTitle_->text() != title || miniTitle_->text() != title)
        return "the now-playing title is '" + npTitle_->text() + "'";
    for (const UpNextRow& r : upNextRows_)
        if (r.title->text().empty()) return "an up-next row is empty";
    if (std::ranges::all_of(spectrum_->levels(), [](float v) { return v <= 0; })) return "the spectrum is flat";
    if (toasts_ != 0) return "a toast showed at the start";
    return {};
}

std::string Player::checkLayout() const {
    const float width = shell_->bounds().w;
    if (mp::layoutFor(width) != mode_)
        return std::string("the ") + mp::layoutName(mode_) + " layout shows at width " +
               std::to_string(static_cast<int>(width));
    const bool wide = mode_ == LayoutMode::Wide;
    if (wide_->visible() != wide || narrow_->visible() == wide) return "both layouts or neither show";
    if (wide) {
        const bool np = page_ == Page::NowPlaying;
        const bool panel = mp::showsNowPlayingPanel(width) && !np;
        if (right_->visible() != panel) return "the now-playing panel shows wrongly at this width";
        if (nowPage_->parent() != (np ? static_cast<wb::Widget*>(center_) : right_))
            return "the now-playing view is in the wrong place";
        if (libraryPage_->visible() == np || albumPage_->visible() == np) return "the library shows with Now Playing";
        if (!transportBar_->visible() || !sidebar_->visible()) return "the transport bar or the sidebar is hidden";
    } else {
        if (libraryPage_->parent() != host_ || albumPage_->parent() != host_ || nowPage_->parent() != host_)
            return "a view is outside the narrow page host";
        const std::array<wb::Widget*, 3> pages{libraryPage_, albumPage_, nowPage_};
        for (std::size_t i = 0; i < pages.size(); ++i)
            if (pages[i]->visible() != (static_cast<std::size_t>(page_) == i))
                return "not exactly the current view shows";
        if (mini_->visible() == (page_ == Page::NowPlaying)) return "the mini-player shows wrongly";
        if (!tabBar_->visible()) return "the tab bar is hidden";
        if (libraryPage_->visible() && shell_->bounds().w <= kNarrowSize.w && grid_->columns() != 2)
            return "the phone-sized grid has " + std::to_string(grid_->columns()) + " columns, not 2";
    }
    return checkFit();
}

std::string Player::checkFit() const {
    const wb::Rect window{0, 0, shell_->bounds().w, shell_->bounds().h};
    const bool narrow = mode_ == LayoutMode::Narrow;
    std::string why;
    // Every widget that shows: depth first, with whether a scrolling ancestor holds it.
    std::vector<std::pair<wb::Widget*, bool>> stack{{shell_, false}};
    while (!stack.empty() && why.empty()) {
        const auto [w, scrolled] = stack.back();
        stack.pop_back();
        if (!w->visible()) continue;
        const wb::Rect b = w->bounds();
        if (!scrolled && (b.x < window.x - 0.5f || b.x + b.w > window.w + 0.5f) && b.w > 0)
            why = std::string(w->typeName()) + " '" + w->tag() + "' leaves the window";
        if (const auto* sa = dynamic_cast<const wb::ScrollArea*>(w);
            sa && sa->scrollsHorizontally() && sa->contentSize().w > sa->viewportSize().w + 0.5f)
            why = std::string(sa->typeName()) + " scrolls sideways";
        if (const auto* l = dynamic_cast<const wb::Label*>(w); l && !l->wrap() && !l->text().empty()) {
            const wb::Style& s = l->style();
            const float need = l->measureText(l->text()).w + s.padding.left + s.padding.right;
            if (b.w + 0.5f < need)
                why = "the label '" + l->text() + "' is " + std::to_string(static_cast<int>(b.w)) + " wide, not " +
                      std::to_string(static_cast<int>(std::ceil(need)));
        }
        if (auto* bt = dynamic_cast<wb::Button*>(w)) {
            // Button::measure has no side effect: the size its text and icons need.
            constexpr float inf = std::numeric_limits<float>::infinity();
            const wb::Size need = bt->measure({inf, inf});
            const std::string name = bt->text().empty() ? "(" + bt->tag() + ")" : bt->text();
            if (b.w + 0.5f < need.w)
                why = "the button " + name + " is " + std::to_string(static_cast<int>(b.w)) + " wide, not " +
                      std::to_string(static_cast<int>(std::ceil(need.w)));
            if (narrow && (b.h + 0.5f < kTouchTarget || b.w + 0.5f < kTouchTarget))
                why = "the button " + name + " is smaller than a touch target (" +
                      std::to_string(static_cast<int>(b.w)) + " x " + std::to_string(static_cast<int>(b.h)) + ")";
        }
        if (const auto* sl = dynamic_cast<const wb::Slider*>(w); sl && narrow && b.h + 0.5f < kTouchTarget)
            why = "a slider is smaller than a touch target";
        if (const auto* item = dynamic_cast<const wb::ViewItem*>(w); item && narrow && b.h + 0.5f < kTouchTarget &&
                                                                     dynamic_cast<const wb::TableBody*>(w->parent()))
            why = "a track row is smaller than a touch target";
        const bool scrolls = scrolled || dynamic_cast<const wb::ScrollArea*>(w) != nullptr;
        for (const auto& c : w->children()) stack.emplace_back(c.get(), scrolls);
    }
    if (!why.empty()) return why;

    // The table's columns fit their widest cell and fill the body's content viewport exactly (no
    // empty section after the last), and the vertical scrollbar has its own room beside them.
    if (table_->visible() && albumPage_->visible()) {
        const wb::TableBody& body = table_->body();
        float sum = 0;
        for (std::size_t i = 0; i < table_->columnCount(); ++i) {
            const float w = table_->displayedColumnWidth(i);
            sum += w;
            if (w + 0.5f < textNeed(*table_, *tracks_, i))
                return "the table's " + table_->column(i).title + " column is narrower than its text";
        }
        const float content = body.contentViewportSize().w;
        if (std::abs(sum - content) > 0.5f)
            return "the table's columns are " + std::to_string(static_cast<int>(sum)) + " wide, not its " +
                   std::to_string(static_cast<int>(content));
        if (body.scrollbarGutter() != wb::ScrollbarGutter::Stable || content > body.bounds().w - wb::ScrollArea::kGutterSize + 0.5f)
            return "the times run under the table's scrollbar";
    }
    // The now-playing view: the cover is a square within the view's width, and the spectrum takes
    // the room below the titles (no empty band); in the wide panel its bars have height to show.
    if (nowPage_->visible()) {
        const wb::Rect cover = npCover_->bounds(), spec = spectrum_->bounds(), artist = npArtist_->bounds();
        if (std::abs(cover.w - cover.h) > 0.5f || cover.w > nowPage_->bounds().w + 0.5f)
            return "the now-playing cover is " + std::to_string(static_cast<int>(cover.w)) + " x " +
                   std::to_string(static_cast<int>(cover.h)) + ", not a square within the view";
        if (spec.y - (artist.y + artist.h) > 16.5f) return "an empty band sits above the spectrum";
        // No empty band around the cover: under it only its margin and the view's spacing.
        const float under = npTitle_->bounds().y - (cover.y + cover.h);
        const float expected = std::as_const(*npCover_).layout().margin.bottom + kNowSpacing;
        if (under > expected + 0.5f)
            return "an empty band of " + std::to_string(static_cast<int>(under - expected)) +
                   " sits under the now-playing cover";
        if (nowPage_->parent() == right_ && spec.h < 120)
            return "the panel's spectrum is " + std::to_string(static_cast<int>(spec.h)) + " tall";
    }
    // The transport bar: what plays starts at the left padding, the volume ends at the right
    // padding, and with the volume slider the controls are centred.
    if (mode_ == LayoutMode::Wide && transportBar_->visible()) {
        const wb::Rect bar = transportBar_->bounds();
        const wb::Insets pad = transportBar_->style().padding;
        const wb::Rect vol = barVolume_->children().front()->bounds(), ctl = barControls_->bounds();
        if (std::abs(barCover_->bounds().x - (bar.x + pad.left)) > 1)
            return "what plays does not start at the transport bar's padding";
        if (std::abs(vol.x + vol.w - (bar.x + bar.w - pad.right)) > 1)
            return "the volume ends " + std::to_string(static_cast<int>(bar.x + bar.w - vol.x - vol.w)) +
                   " from the transport bar's right edge";
        if (wide_t_.volume->visible() && std::abs(ctl.x + ctl.w * 0.5f - (bar.x + bar.w * 0.5f)) > 2)
            return "the transport controls are not centred";
    }
    // The grid: even margins on the left and the right of a full row, and the cells clear of the
    // vertical scrollbar.
    if (libraryPage_->visible() && grid_->columns() > 0 && grid_->count() >= grid_->columns()) {
        const wb::ViewItem *first = itemAt(*grid_, 0), *last = itemAt(*grid_, grid_->columns() - 1);
        const wb::Rect g = grid_->bounds();
        if (first && last) {
            const float left = first->bounds().x - g.x, right = g.x + g.w - (last->bounds().x + last->bounds().w);
            if (std::abs(left - right) > 2)
                return "the grid's margins are " + std::to_string(static_cast<int>(left)) + " and " +
                       std::to_string(static_cast<int>(right));
            if (grid_->scrollbarGutter() != wb::ScrollbarGutter::StableBothEdges || right < wb::ScrollArea::kGutterSize)
                return "the grid's cells run under its scrollbar";
        }
    }
    // Any track's title fits where the current one shows: the mini-player's slot and the
    // now-playing view.
    float widest = 0, widestNp = 0;
    for (const mp::Album& a : library_)
        for (const mp::Track& t : a.tracks) {
            widest = std::max(widest, miniTitle_->measureText(t.title).w);
            widestNp = std::max(widestNp, npTitle_->measureText(t.title).w);
        }
    if (narrow && mini_->visible() && widest > miniTitle_->bounds().w + 0.5f)
        return "the longest track title does not fit the mini-player";
    if (nowPage_->visible() && widestNp > nowPage_->bounds().w + 0.5f)
        return "the longest track title does not fit the now-playing view";
    // The grid's titles fit their cells, which fill the row: as many columns of at least the
    // minimum cell as fit.
    if (grid_->visible() && libraryPage_->visible()) {
        const wb::Style cell = grid_->resolveStyle("GridCell", "", {});
        const float room = grid_->cellBox().w - cell.padding.left - cell.padding.right;
        for (const mp::Album& a : library_)
            if (grid_->measureText(a.title, {.style = &cell}).w > room + 0.5f)
                return "the album title '" + a.title + "' is cut in its cell";
        const wb::Insets pad = grid_->style().padding;
        const float inner = grid_->contentViewportSize().w - pad.left - pad.right;
        const float gap = mode_ == LayoutMode::Narrow ? mp::kNarrowCellGap : mp::kWideCellGap;
        const auto columns = static_cast<float>(grid_->columns());
        if (grid_->cellSpacing() != gap) return "the grid's cell gap does not follow the layout";
        if (std::abs(columns * grid_->cellBox().w + (columns - 1) * gap - inner) > 0.5f)
            return "the grid's " + std::to_string(grid_->columns()) + " columns do not fill its width";
        if ((columns + 1) * minCell() + columns * gap <= inner)
            return "the grid has " + std::to_string(grid_->columns()) + " columns, and one more would fit";
    }
    return {};
}

std::string Player::checkFontScale() {
    // The columns and cells must follow the font scale alone, with no resize or theme change.
    const auto fits = [this]() -> std::string {
        if (table_->body().bounds().w > 0)
            for (std::size_t i = 0; i < table_->columnCount(); ++i)
                if (table_->displayedColumnWidth(i) + 0.5f < textNeed(*table_, *tracks_, i))
                    return "the " + table_->column(i).title + " column is too narrow";
        if (grid_->contentViewportSize().w > 0) {
            const wb::Style cell = grid_->resolveStyle("GridCell", "", {});
            const float text = grid_->measureText("Ag", {.style = &cell}).h;
            if (grid_->minCellWidth() != minCell() || grid_->cellBox().w + 0.01f < minCell())
                return "the grid's cells kept their width";
            const float art = grid_->cellBox().w - cell.padding.left - cell.padding.right;
            if (std::abs(grid_->cellBox().h - std::floor(art + cell.padding.top + text + 18)) > 0.5f)
                return "the grid's cells kept their height";
        }
        return {};
    };
    std::string why;
    const auto check = [&](const char* what) {
        ctx_.update(0);
        if (std::string w = fits(); why.empty() && !w.empty()) why = std::string(what) + ": " + w;
    };
    const wb::ScalePreset preset = ctx_.scalePreset();
    wb::ScalePreset larger = preset;
    larger.fontScale *= 1.5f;
    ctx_.setScalePreset(larger);
    check("a scale preset with larger text");
    ctx_.setScalePreset(preset);
    check("the first scale preset again");
    const wb::TextScaleSettings settings = ctx_.textScaleSettings();
    const float system = ctx_.systemTextScale();
    wb::TextScaleSettings follow = settings;
    follow.followSystem = true;
    follow.maxScale = std::max(follow.maxScale, 2.f);
    ctx_.setTextScaleSettings(follow);
    ctx_.setSystemTextScale(system * 1.5f);
    check("a larger system text size");
    ctx_.setSystemTextScale(system);
    check("the first system text size again");
    ctx_.setTextScaleSettings(settings);
    ctx_.update(0);
    return why;
}

std::vector<Step> Player::narrowTour() {
    std::vector<Step> s;
    s.push_back({"narrow layout", [this] {
                     if (mode_ != LayoutMode::Narrow) return std::string("the layout is not narrow");
                     if (std::string why = checkLayout(); !why.empty()) return why;
                     if (page_ != Page::Library) click(*tabs_[0]);
                     return std::string();
                 }});
    s.push_back({"swipe to the album", [this] {
                     if (page_ != Page::Library) return std::string("the Library tab did not open the library");
                     swipe(-160);
                     if (page_ != Page::Album) return std::string("a swipe left did not open the album");
                     return std::string();
                 }});
    s.push_back({"long press a track", [this] {
                     settle();
                     if (std::string why = checkLayout(); !why.empty()) return why;
                     const wb::ViewItem* row = itemAt(table_->body(), 1);
                     if (!row) return std::string("the second track row is not shown");
                     longPress(centreOf(row->bounds()));
                     if (!trackMenu_->isOpen()) return std::string("a long press did not open the track menu");
                     if (table_->current() != std::optional<wb::ItemKey>(1))
                         return std::string("the long press did not pick its track");
                     wb::MenuItem* add = menuItem("Add to queue");
                     if (!add) return std::string("the menu has no Add to queue");
                     click(*add);
                     ++expectedToasts_;
                     const TrackRef want{shownAlbum_, 1};
                     if (playback_.queue().empty() || !(playback_.queue().back() == want))
                         return std::string("Add to queue did not queue the track");
                     if (trackMenu_->isOpen()) return std::string("the menu stayed open");
                     return std::string();
                 }});
    s.push_back({"swipe to now playing", [this] {
                     swipe(-160);
                     if (page_ != Page::NowPlaying) return std::string("a swipe left did not open Now Playing");
                     return std::string();
                 }});
    s.push_back({"seek", [this] {
                     if (std::string why = checkLayout(); !why.empty()) return why;
                     clickSlider(*narrow_t_.seek, 0.25f);
                     const double want = 0.25 * playback_.duration();
                     if (std::abs(playback_.position() - want) > 0.02 * playback_.duration())
                         return "the seek went to " + mp::formatTime(playback_.position()) + ", not " +
                                mp::formatTime(want);
                     swipe(160);
                     if (page_ != Page::Album) return std::string("a swipe right did not go back to the album");
                     return std::string();
                 }});
    s.push_back({"library tab", [this] {
                     // The toast from Add to queue covers the tab bar until it closes: wait it out.
                     ctx_.update(2.5);
                     click(*tabs_[0]);
                     if (page_ != Page::Library) return std::string("the Library tab did not open the library");
                     return std::string();
                 }});
    return s;
}

// The album the wide tour clicks (a namespace constant: MSVC does not let a [this] lambda read a
// local constexpr without capturing it).
constexpr std::size_t kOther = 5;

std::vector<Step> Player::wideTour() {
    std::vector<Step> s;
    s.push_back({"wide layout", [this] {
                     if (mode_ != LayoutMode::Wide) return std::string("the layout is not wide");
                     if (std::string why = checkLayout(); !why.empty()) return why;
                     if (page_ != Page::Library) click(*nav_[0]);
                     grid_->scrollToIndex(kOther);
                     return std::string();
                 }});
    s.push_back({"select an album", [this] {
                     if (page_ != Page::Library) return std::string("Library in the sidebar did not open the library");
                     const wb::ViewItem* cell = itemAt(*grid_, kOther);
                     if (!cell) return std::string("the album's cell is not shown");
                     const TrackRef playing = playback_.current();
                     click(*cell);
                     if (!grid_->selection().contains(kOther) || shownAlbum_ != kOther)
                         return std::string("a click did not select the album");
                     if (table_->body().count() != library_[kOther].tracks.size())
                         return std::string("the table does not list the clicked album");
                     if (!(playback_.current() == playing)) return std::string("selecting an album changed the track");
                     return std::string();
                 }});
    s.push_back({"long press a track", [this] {
                     const wb::ViewItem* row = itemAt(table_->body(), 2);
                     if (!row) return std::string("the third track row is not shown");
                     longPress(centreOf(row->bounds()));
                     if (!trackMenu_->isOpen()) return std::string("a long press did not open the track menu");
                     wb::MenuItem* next = menuItem("Play next");
                     if (!next) return std::string("the menu has no Play next");
                     click(*next);
                     ++expectedToasts_;
                     const TrackRef want{kOther, 2};
                     if (playback_.queue().empty() || !(playback_.queue().front() == want))
                         return std::string("Play next did not queue the track first");
                     return std::string();
                 }});
    s.push_back({"seek", [this] {
                     clickSlider(*wide_t_.seek, 0.6f);
                     const double want = 0.6 * playback_.duration();
                     if (std::abs(playback_.position() - want) > 0.02 * playback_.duration())
                         return "the seek went to " + mp::formatTime(playback_.position()) + ", not " +
                                mp::formatTime(want);
                     click(*nav_[1]);
                     return std::string();
                 }});
    s.push_back({"now playing view", [this] {
                     if (page_ != Page::NowPlaying) return std::string("Now Playing in the sidebar did not open it");
                     if (std::string why = checkLayout(); !why.empty()) return why;
                     click(*nav_[0]);
                     return std::string();
                 }});
    s.push_back({"play the album", [this] {
                     if (page_ != Page::Library) return std::string("Library in the sidebar did not open the library");
                     if (std::string why = checkLayout(); !why.empty()) return why;
                     click(*albumPlay_);
                     if (!(playback_.current() == TrackRef{kOther, 0}) || !playback_.playing())
                         return std::string("the album's Play did not play its first track");
                     const std::size_t queued = playback_.queue().size();
                     click(*wide_t_.next);
                     if (!(playback_.current() == TrackRef{kOther, 2}) || playback_.queue().size() + 1 != queued)
                         return std::string("next did not play the queued track");
                     click(*wide_t_.previous);
                     if (!(playback_.current() == TrackRef{kOther, 1}))
                         return std::string("previous did not go back a track");
                     return std::string();
                 }});
    s.push_back({"mute and like", [this] {
                     // Toasts show over the bar's right end, where the volume group is: wait out
                     // Play next's, and mute before liking.
                     ctx_.update(3.5);
                     click(*wide_t_.mute);
                     if (!playback_.muted()) return std::string("the mute button did not mute");
                     for (const Transport* tr : {&wide_t_, &narrow_t_})
                         if (tr->mute && !tr->mute->checked())
                             return std::string("a mute button is not checked while muted");
                     const TrackRef t = playback_.current();
                     const bool before = liked_[t.album][t.track];
                     click(*wide_t_.like);
                     ++expectedToasts_;
                     if (liked_[t.album][t.track] == before) return std::string("the like button did nothing");
                     for (const Transport* tr : {&wide_t_, &narrow_t_})
                         if (tr->like && tr->like->checked() == before)
                             return std::string("a like button's checked state does not follow the like");
                     return std::string();
                 }});
    return s;
}

std::vector<Step> Player::script() {
    std::vector<Step> s;
    s.push_back({"opening", [this] {
                     if (std::string why = checkOpening(); !why.empty()) return why;
                     return checkLayout();
                 }});
    s.push_back({"pause", [this] {
                     wb::Button* play = mode_ == LayoutMode::Wide ? wide_t_.play
                                        : page_ == Page::NowPlaying ? narrow_t_.play
                                                                    : miniPlay_;
                     click(*play);
                     if (playback_.playing()) return std::string("the play button did not pause");
                     return std::string();
                 }});
    s.push_back({"resume", [this] {
                     if (playback_.position() != snap_.playback.position())
                         return std::string("the position moved while paused");
                     if (!(playback_.energy() < 1)) return std::string("the spectrum did not settle while paused");
                     wb::Button* play = mode_ == LayoutMode::Wide ? wide_t_.play
                                        : page_ == Page::NowPlaying ? narrow_t_.play
                                                                    : miniPlay_;
                     click(*play);
                     if (!playback_.playing()) return std::string("the play button did not resume");
                     return std::string();
                 }});
    s.push_back({"larger text", [this] { return checkFontScale(); }});
    const wb::Size start = opts_.narrow ? kNarrowSize : kWideSize;
    if (opts_.sweep) {
        float previous = start.w;
        for (const float w : kSweep) {
            s.push_back({"width " + std::to_string(static_cast<int>(w)), [this, previous, w] {
                             if (std::string why = checkLayout(); !why.empty())
                                 return "at width " + std::to_string(static_cast<int>(previous)) + ": " + why;
                             resizeWindow({w, w <= kNarrowSize.w ? kNarrowSize.h : kWideSize.h});
                             return std::string();
                         }});
            previous = w;
        }
        s.push_back({"swept", [this] { return checkLayout(); }});
        return s;
    }
    const wb::Size other = opts_.narrow ? kWideSize : kNarrowSize;
    std::vector<Step> first = opts_.narrow ? narrowTour() : wideTour();
    std::vector<Step> second = opts_.narrow ? wideTour() : narrowTour();
    for (Step& st : first) s.push_back(std::move(st));
    s.push_back({"resize across the threshold", [this, other] {
                     resizeWindow(other);
                     return std::string();
                 }});
    for (Step& st : second) s.push_back(std::move(st));
    s.push_back({"resize back", [this, start] {
                     resizeWindow(start);
                     return std::string();
                 }});
    s.push_back({"back", [this, start] {
                     const LayoutMode want = mp::layoutFor(start.w);
                     if (mode_ != want) return std::string("the layout did not switch back");
                     return checkLayout();
                 }});
    return s;
}

std::string Player::checkEnd() const {
    if (!theme_->ok()) return "the theme file did not parse";
    if (!theme_->diagnostics().empty())
        return "the theme file has diagnostics: " + theme_->diagnostics().front().format();
    // The playback is what a replay of the frames since the last action gives.
    mp::Playback replay = snap_.playback;
    for (std::uint64_t i = snap_.advanced; i < advanced_; ++i) replay.advance(kFrameStep);
    if (!(replay.current() == playback_.current()) || replay.position() != playback_.position() ||
        replay.energy() != playback_.energy())
        return "the playback is not deterministic: " + mp::formatTime(playback_.position()) + " against " +
               mp::formatTime(replay.position());
    if (advanced_ == snap_.advanced) return "no frame advanced the playback after the last step";
    // The spectrum shows the levels of the track at its position.
    std::array<float, mp::kBands> want{};
    mp::spectrumAt(library_, playback_.current(), playback_.position(), want);
    const auto k = static_cast<float>(playback_.energy()) * volumeFactor();
    for (std::size_t i = 0; i < mp::kBands; ++i)
        if (std::abs(spectrum_->levels()[i] - want[i] * k) > 1e-5f) return "the spectrum does not show its levels";
    if (toasts_ != expectedToasts_)
        return std::to_string(toasts_) + " toasts posted, not " + std::to_string(expectedToasts_);
    return checkLayout();
}


}  // namespace media_player::gui
