// Media player: a music player for an invented service ("Auralis") with a library of made-up
// albums (library.cpp: a fixed album table, seeded track titles and lengths, cover art generated
// in code), simulated playback and a spectrum the example paints itself. No audio plays and
// every name is invented. main.cpp builds the window (player.hpp) and keeps it in step with
// playback; smoke.cpp holds the --exit run; widgets.cpp the example's own widgets.
//
// - Two layouts, switched live as the window's width crosses kNarrowBelow (720 layout units; the
//   shell column's resized signal, so a resize switches within the same frame):
//   - Wide: a sidebar (Library, Now Playing, recently played albums), the album grid (a GridView
//     of generated covers, the opening album selected) above the selected album's card (cover,
//     details, a Play pill and its tracks in a TableView), the now-playing panel on the right
//     (from kNowPlayingPanelFrom, 1080: a large cover, the spectrum, the next three tracks) and a
//     transport bar at the bottom (like, previous, play/pause, next, a seek Slider with the
//     times, mute and, from a window 900 wide, a volume Slider). Now Playing in the sidebar shows
//     the panel's view large in the middle. When the middle column is at least 700 wide the
//     album's cover and details sit beside its tracks, otherwise above them.
//   - Narrow (a phone, --narrow opens at 390 x 844): one view at a time (Library, Album, Now
//     Playing) under a header, a bottom tab bar, and a mini-player (cover, title, play, next and
//     a thin progress bar; a tap opens Now Playing) above it on the first two views. Now Playing
//     carries its own seek, transport and volume controls. A horizontal swipe on the view moves
//     to the neighbouring one (a PanRecognizer: the grid and the list scroll only vertically, so
//     a sideways pan is the page's). Every button, slider and track row is at least 44 units
//     tall here (touch-sized targets).
//   The grid's cell size and the track table's column widths follow the width: the grid fits
//   whole columns of cells at least as wide as the widest album title (and 140), widened to fill
//   the row; the number and time columns fit their widest text (measured with the theme's fonts,
//   as TableView::fitColumn does, over every track) and the title column takes the rest.
// - Theme: media_player.wbtheme, read in place with hot reload (WIDGETBOX_THEME_DIR overrides the
//   folder): the built-in dark rules over the example's tokens with an amber accent, and the
//   example's rules. The icons are SVG files (icons/) drawn as skins of the example's Icon
//   widget, tinted per tag, so icon buttons are Buttons holding an Icon.
// - Long press (a touch held still) on a track opens its menu (Play now, Play next, Add to
//   queue: the track table's context menu, which item views open on a touch hold; a right click
//   opens it too); the last two and the like button post toasts (2 s on a phone, where they
//   cover the tab bar while they show).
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
// album's card. The --exit run reaches the gestures as the data views smoke does: touch events
// queued on the Context, with Context::update steps of simulated time for the long press (no
// test hook of its own).
//
// Flags (the smoke tests run them under the offscreen video driver):
//   --narrow        open at 390 x 844 (the narrow layout) instead of 1440 x 900;
//   --now-playing   open on the Now Playing view;
//   --sweep         with --exit: instead of the gestures, resize across the threshold in steps
//                   (1440, 1100, 1079, 721, 720, 719, 500, 390, 719, 720, 1440 wide), checking
//                   the layout at each;
//   --frames <n>    with --exit, quit after n frames (default 360);
//   --exit          quit after the frames, then check the run. While it runs it drives the player
//                   through queued input at even steps of the frames: the opening state (an album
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
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>

#include <widgetbox/animation.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/gesture.hpp>
#include <widgetbox/text_cache.hpp>
#include <widgetbox/theme.hpp>
#include <widgetbox/toast.hpp>

#include "player.hpp"

namespace media_player::gui {

namespace {

// The folder of media_player.wbtheme and icons/, read in place (WIDGETBOX_THEME_DIR overrides it).
std::string themeDir() {
    if (const char* dir = SDL_getenv("WIDGETBOX_THEME_DIR"); dir && *dir) return dir;
    return WB_MEDIA_PLAYER_DIR;
}

}  // namespace

Player::Player(wb::App& app, const Options& o)
    : app_(app), ctx_(app.context()), win_(app.window()), opts_(o),
      playback_(library_, {kOpeningAlbum, kOpeningTrack},
                kOpeningFraction * library_[kOpeningAlbum].tracks[kOpeningTrack].seconds),
      snap_{playback_, 0} {
    theme_ = &app.loadTheme(themeDir() + "/media_player.wbtheme");
    for (const mp::Album& a : library_) liked_.emplace_back(a.tracks.size(), false);
    liked_[kOpeningAlbum][kOpeningTrack] = true;
    page_ = o.nowPlaying ? Page::NowPlaying : Page::Library;
    makeArt();
    albums_ = std::make_shared<AlbumsModel>(library_, covers_);
    tracks_ = std::make_shared<TracksModel>(library_, playingIcon_);

    shell_ = &win_.root().add<wb::Column>();
    shell_->setTag("shell");
    buildLibraryPage();
    buildAlbumPage();
    buildNowPlayingPage();
    buildWide();
    buildNarrow();
    trackMenu_ = &buildTrackMenu();
    table_->body().setContextMenu(trackMenu_);

    placeAlbum();
    selectAlbum(kOpeningAlbum, false);
    mode_ = mp::layoutFor(win_.size().w / ctx_.userScale());
    placePages();
    refresh();
    // The breakpoints follow the shell's and the middle column's widths; the grid's cells, the
    // table's columns and the now-playing cover follow their own widths, the album shown and the
    // theme's fonts.
    conns_.emplace_back(shell_->resized.connect([this](wb::Size) { onShellResized(); }));
    conns_.emplace_back(center_->resized.connect([this](wb::Size) { fitAlbum(); }));
    conns_.emplace_back(grid_->resized.connect([this](wb::Size) { fitGrid(); }));
    conns_.emplace_back(table_->body().resized.connect([this](wb::Size) { fitTable(); }));
    conns_.emplace_back(nowPage_->resized.connect([this](wb::Size) { fitNowPlaying(); }));
    conns_.emplace_back(theme_->reloaded.connect([this] {
        fitGrid();
        fitTable();
    }));
    if (!opts_.exitAfter) startDriver();
}

Player::~Player() {
    conns_.clear();
    // The window's widgets (and their textures' users) go with the App's Context; the textures
    // this player made go now.
    for (const wb::TextureId t : covers_) ctx_.destroyTexture(t);
    if (playingIcon_ != wb::TextureId::Invalid) ctx_.destroyTexture(playingIcon_);
}

void Player::makeArt() {
    covers_.reserve(library_.size());
    for (const mp::Album& a : library_) {
        const std::vector<std::byte> px = mp::coverPixels(a, kCoverPixels, 22);
        const wb::TextureId id = ctx_.createTexture({kCoverPixels, kCoverPixels, wb::PixelFormat::RGBA8}, px);
        if (id == wb::TextureId::Invalid) throw std::runtime_error("cannot create a cover texture");
        covers_.push_back(id);
    }
    // The table's "now playing" mark: three bars, white (tinted with the row's colour).
    constexpr int n = 32;
    std::vector<std::byte> px(static_cast<std::size_t>(n * n * 4), std::byte{0});
    constexpr std::array<int, 3> heights{16, 26, 20};
    for (int b = 0; b < 3; ++b)
        for (int y = n - 3 - heights[static_cast<std::size_t>(b)]; y < n - 3; ++y)
            for (int x = 4 + b * 9; x < 4 + b * 9 + 6; ++x) {
                const auto i = static_cast<std::size_t>((y * n + x) * 4);
                for (int c = 0; c < 4; ++c) px[i + static_cast<std::size_t>(c)] = std::byte{255};
            }
    playingIcon_ = ctx_.createTexture({n, n, wb::PixelFormat::RGBA8}, px);
}

// --- Building ------------------------------------------------------------------------------

wb::Button& Player::iconButton(wb::Widget& parent, std::string_view icon, std::string name, std::string_view tag) {
    auto& b = parent.add<wb::Button>("");
    b.setTag(std::string(tag));
    b.add<mp::Icon>(icon);
    b.setTooltip(name);
    b.setAccessibleName(std::move(name));
    b.layout().crossAlign = wb::Align::Center;
    b.layout().minSize = {kTouchTarget, kTouchTarget};  // a squeezed row shrinks its sliders instead
    return b;
}

void Player::buildTransportButtons(wb::Widget& parent, Transport& t, bool withLike) {
    auto& row = parent.add<wb::Row>();
    row.setSpacing(10);
    row.layout().crossAlign = wb::Align::Center;
    if (withLike) {
        t.like = &iconButton(row, "heart", "Like");
        t.likeIcon = static_cast<mp::Icon*>(t.like->children().front().get());
    }
    t.previous = &iconButton(row, "previous", "Previous track");
    t.play = &iconButton(row, "pause", "Pause", "play");
    t.playIcon = static_cast<mp::Icon*>(t.play->children().front().get());
    t.next = &iconButton(row, "next", "Next track");
}

void Player::buildSeekRow(wb::Widget& parent, Transport& t) {
    auto& row = parent.add<wb::Row>();
    row.setSpacing(12);
    const float timeW = timeLabelWidth();
    t.elapsed = &row.add<wb::Label>("0:00");
    t.elapsed->setTag("time");
    t.elapsed->layout().minSize.w = timeW;
    t.elapsed->layout().crossAlign = wb::Align::Center;
    t.seek = &row.add<wb::Slider>(0.f, 1.f, 0.f);
    t.seek->setAccessibleName("Seek");
    t.seek->layout().stretch = 1;
    t.seek->layout().minSize.w = 80;
    t.seek->layout().preferred.h = kTouchTarget;
    t.total = &row.add<wb::Label>("0:00");
    t.total->setTag("time");
    t.total->layout().minSize.w = timeW;
    t.total->layout().crossAlign = wb::Align::Center;
}

void Player::buildVolume(wb::Widget& parent, Transport& t) {
    auto& row = parent.add<wb::Row>();
    row.setSpacing(6);
    row.layout().crossAlign = wb::Align::Center;
    t.mute = &iconButton(row, "volume", "Mute");
    t.muteIcon = static_cast<mp::Icon*>(t.mute->children().front().get());
    t.volume = &row.add<wb::Slider>(0.f, 1.f, playback_.volume());
    t.volume->setAccessibleName("Volume");
    t.volume->layout().stretch = 1;
    t.volume->layout().preferred.w = 120;
    t.volume->layout().minSize.w = 96;
    t.volume->layout().preferred.h = kTouchTarget;
}

void Player::connectTransport(Transport& t) {
    if (t.like) t.like->onClick([this] { toggleLike(); });
    t.previous->onClick([this] {
        playback_.previous();
        refresh();
    });
    t.play->onClick([this] { togglePlay(); });
    t.next->onClick([this] {
        playback_.next();
        refresh();
    });
    conns_.emplace_back(t.seek->changed.connect([this](float v) {
        playback_.seek(v);
        refresh();
    }));
    if (t.mute)
        t.mute->onClick([this] {
            playback_.setMuted(!playback_.muted());
            refresh();
        });
    if (t.volume)
        conns_.emplace_back(t.volume->changed.connect([this](float v) {
            playback_.setVolume(v);
            if (playback_.muted()) playback_.setMuted(false);
            refresh();
        }));
}

void Player::buildLibraryPage() {
    libraryPage_ = &shell_->add<wb::Column>();
    libraryPage_->setSpacing(10);
    auto& head = libraryPage_->add<wb::Row>();
    head.setSpacing(12);
    auto& titles = head.add<wb::Column>();
    titles.setSpacing(2);
    titles.add<wb::Label>("Your library").setTag("h1");
    std::size_t songs = 0;
    for (const mp::Album& a : library_) songs += a.tracks.size();
    libraryCount_ = &titles.add<wb::Label>(std::to_string(library_.size()) + " albums \xC2\xB7 " + std::to_string(songs) +
                                           " songs");
    libraryCount_->setTag("muted");
    grid_ = &libraryPage_->add<wb::GridView>();
    grid_->setAccessibleName("Albums");
    grid_->setDirections(false, true);
    grid_->setModel(albums_);
    grid_->layout().stretch = 1;
    grid_->onSelectionChanged([this] {
        if (syncing_ || grid_->selection().empty()) return;
        selectAlbum(static_cast<std::size_t>(grid_->selection().ranges().front().first), true);
    });
    grid_->onActivated([this](wb::ItemKey k) {
        if (k >= library_.size()) return;
        playback_.play({static_cast<std::size_t>(k), 0});
        startDriver();
        refresh();
    });
}

void Player::buildAlbumPage() {
    // The cover and the details sit in a row above the tracks, or (placeAlbum, a roomy wide
    // layout) in a column beside them.
    albumPage_ = &shell_->add<wb::Panel>();
    albumPage_->setTag("album-card");
    albumPage_->setSpacing(12);
    albumHead_ = &albumPage_->add<wb::Row>();
    albumHead_->setSpacing(16);
    auto& body = albumPage_->add<wb::Row>();
    body.setSpacing(20);
    body.layout().stretch = 1;
    body.layout().preferred.h = 0;
    albumSide_ = &body.add<wb::Column>();
    albumSide_->setSpacing(10);
    albumSide_->layout().preferred.w = 210;
    albumSide_->layout().minSize.w = 210;
    albumCover_ = &albumHead_->add<wb::Image>(covers_[kOpeningAlbum], wb::Size{112, 112});
    albumCover_->layout().preferred = wb::Size{112, 112};
    albumCover_->layout().crossAlign = wb::Align::Start;
    albumInfo_ = &albumHead_->add<wb::Column>();
    albumInfo_->setSpacing(3);
    albumInfo_->layout().stretch = 1;
    albumInfo_->add<wb::Label>("ALBUM").setTag("small");
    albumTitle_ = &albumInfo_->add<wb::Label>("");
    albumTitle_->setTag("h2");
    albumArtist_ = &albumInfo_->add<wb::Label>("");
    albumArtist_->setTag("strong");
    albumMeta_ = &albumInfo_->add<wb::Label>("");
    albumMeta_->setTag("muted");
    albumSummary_ = &albumInfo_->add<wb::Label>("");
    albumSummary_->setTag("muted");
    albumPlay_ = &albumInfo_->add<wb::Button>("Play");
    albumPlay_->setTag("pill");
    albumPlay_->add<mp::Icon>("pill-play", 20);
    albumPlay_->setAccessibleName("Play the album");
    albumPlay_->layout().crossAlign = wb::Align::Start;
    albumPlay_->layout().margin = {0, 8, 0, 0};
    albumPlay_->onClick([this] {
        playback_.play({shownAlbum_, 0});
        startDriver();
        refresh();
    });

    table_ = &body.add<wb::TableView>();
    table_->setColumns({
        {.title = "#", .width = 32, .minWidth = 16, .resizable = false, .sortable = false, .align = wb::Align::End,
         .modelColumn = TracksModel::kNumber},
        {.title = "Title", .width = 240, .minWidth = 16, .resizable = false, .sortable = false,
         .modelColumn = TracksModel::kTitle},
        {.title = "Time", .width = 56, .minWidth = 16, .resizable = false, .sortable = false, .align = wb::Align::Center,
         .modelColumn = TracksModel::kTime},
    });
    table_->setStretchLastColumn(true);
    table_->setSortingEnabled(false);
    table_->setModel(tracks_);
    table_->body().setDirections(false, true);
    table_->body().setAccessibleName("Tracks");
    table_->layout().stretch = 1;
    table_->onActivated([this](wb::ItemKey k) {
        playback_.play({shownAlbum_, static_cast<std::size_t>(k)});
        startDriver();
        refresh();
    });
}

void Player::buildNowPlayingPage() {
    nowPage_ = &shell_->add<wb::Column>();
    nowPage_->setSpacing(10);
    npCover_ = &nowPage_->add<wb::Image>(covers_[kOpeningAlbum], wb::Size{160, 160});
    npCover_->setFit(wb::ImageFit::Contain);
    // The cover and the spectrum share the view's spare height, the cover first: it grows to a
    // square as wide as the view (fitNowPlaying caps it there) and the spectrum takes the rest.
    npCover_->layout().stretch = 3;
    npCover_->layout().minSize = {120, 120};
    npCover_->layout().margin = {0, 0, 0, 6};
    npTitle_ = &nowPage_->add<wb::Label>("");
    npTitle_->setTag("np-title");
    npTitle_->layout().crossAlign = wb::Align::Center;
    npArtist_ = &nowPage_->add<wb::Label>("");
    npArtist_->setTag("np-artist");
    npArtist_->layout().crossAlign = wb::Align::Center;
    spectrum_ = &nowPage_->add<mp::Spectrum>();
    spectrum_->layout().margin = {8, 6, 8, 0};
    spectrum_->layout().stretch = 1;
    spectrum_->layout().minSize.h = 72;
    // The narrow layout's own controls.
    narrowControls_ = &nowPage_->add<wb::Column>();
    narrowControls_->setSpacing(6);
    buildSeekRow(*narrowControls_, narrow_t_);
    buildTransportButtons(*narrowControls_, narrow_t_, true);
    buildVolume(*narrowControls_, narrow_t_);
    connectTransport(narrow_t_);
    // The wide layout's up next.
    upNext_ = &nowPage_->add<wb::Column>();
    upNext_->setSpacing(8);
    upNext_->add<wb::Label>("UP NEXT").setTag("section");
    for (UpNextRow& r : upNextRows_) {
        auto& row = upNext_->add<wb::Row>();
        row.setSpacing(10);
        r.cover = &row.add<wb::Image>(covers_[0], wb::Size{40, 40});
        r.cover->layout().preferred = wb::Size{40, 40};
        auto& text = row.add<wb::Column>();
        text.setSpacing(1);
        text.layout().crossAlign = wb::Align::Center;
        r.title = &text.add<wb::Label>("");
        r.title->setTag("up-next");
        r.artist = &text.add<wb::Label>("");
        r.artist->setTag("small");
    }
}

void Player::buildWide() {
    wide_ = &shell_->add<wb::Column>();
    wide_->layout().stretch = 1;
    auto& body = wide_->add<wb::Row>();
    body.layout().stretch = 1;
    body.layout().preferred.h = 0;  // what the transport bar leaves

    sidebar_ = &body.add<wb::Panel>();
    sidebar_->setTag("sidebar");
    sidebar_->setSpacing(4);
    sidebar_->layout().preferred.w = 240;
    sidebar_->layout().minSize.w = 240;
    auto& brand = sidebar_->add<wb::Row>();
    brand.setSpacing(10).setPadding({6, 2, 0, 16});
    auto& logo = brand.add<mp::Icon>("logo", 28);
    logo.layout().crossAlign = wb::Align::Center;
    auto& name = brand.add<wb::Label>("Auralis");
    name.setTag("brand");
    name.layout().crossAlign = wb::Align::Center;
    sidebar_->add<wb::Label>("BROWSE").setTag("section");
    constexpr std::array<std::pair<std::string_view, std::string_view>, 2> kNav{
        {{"Library", "library"}, {"Now Playing", "now-playing"}}};
    for (std::size_t i = 0; i < kNav.size(); ++i) {
        auto& b = sidebar_->add<wb::Button>(std::string(kNav[i].first));
        navIcons_[i] = &b.add<mp::Icon>(kNav[i].second, 22);
        b.onClick([this, i] { showPage(i == 0 ? Page::Library : Page::NowPlaying, false); });
        nav_[i] = &b;
    }
    sidebar_->add<wb::Label>("RECENTLY PLAYED").setTag("section");
    for (const std::size_t album : kRecent) {
        auto& b = sidebar_->add<wb::Button>(library_[album].title);
        b.setTag("nav");
        auto& cover = b.add<wb::Image>(covers_[album], wb::Size{28, 28});
        cover.layout().preferred = wb::Size{28, 28};
        b.setAccessibleName("Open " + library_[album].title);
        b.onClick([this, album] {
            selectAlbum(album, false);
            showPage(Page::Library, false);
        });
    }
    sidebar_->add<wb::Spacer>().layout().stretch = 1;
    auto& device = sidebar_->add<wb::Label>("Simulated playback \xC2\xB7 no audio");
    device.setTag("small");
    device.setWrap(true);

    center_ = &body.add<wb::Column>();
    center_->setPadding({24, 20, 24, 16}).setSpacing(16);
    center_->layout().stretch = 1;
    // Its width is what the sidebar and the panel leave, never its content's (the table's columns
    // follow the width, so measuring them would feed back).
    center_->layout().preferred.w = 0;

    right_ = &body.add<wb::Panel>();
    right_->setTag("now-playing");
    right_->layout().preferred.w = 340;
    right_->layout().minSize.w = 340;
    right_->layout().margin = {0, 16, 16, 16};

    // The transport bar: what plays, the controls with the seek row, the volume.
    transportBar_ = &wide_->add<wb::Panel>();
    transportBar_->setTag("transport");
    // Laid out as [what plays][gap][controls][gap][volume]: the two sides are the same width
    // while the volume slider shows, so the controls stay centred and the volume ends at the
    // bar's right padding, as what plays starts at its left (setBarSides).
    auto& bar = transportBar_->add<wb::Row>();
    auto& now = bar.add<wb::Row>();
    barNow_ = &now;
    now.setSpacing(12);
    barCover_ = &now.add<wb::Image>(covers_[kOpeningAlbum], wb::Size{56, 56});
    barCover_->layout().preferred = wb::Size{56, 56};
    barCover_->layout().crossAlign = wb::Align::Center;
    auto& titles = now.add<wb::Column>();
    titles.setSpacing(2);
    titles.layout().crossAlign = wb::Align::Center;
    titles.layout().stretch = 1;
    barTitle_ = &titles.add<wb::Label>("");
    barTitle_->setTag("strong");
    barArtist_ = &titles.add<wb::Label>("");
    barArtist_->setTag("muted");
    auto& gapLeft = bar.add<wb::Spacer>();
    gapLeft.layout().stretch = 1;
    gapLeft.layout().minSize.w = 20;
    auto& controls = bar.add<wb::Column>();
    barControls_ = &controls;
    controls.setSpacing(0);
    controls.layout().stretch = 2;
    controls.layout().maxSize.w = 640;
    buildTransportButtons(controls, wide_t_, true);
    buildSeekRow(controls, wide_t_);
    auto& gapRight = bar.add<wb::Spacer>();
    gapRight.layout().stretch = 1;
    gapRight.layout().minSize.w = 20;
    auto& volume = bar.add<wb::Column>();
    barVolume_ = &volume;
    volume.layout().crossAlign = wb::Align::Center;
    buildVolume(volume, wide_t_);
    volume.children().front()->layout().crossAlign = wb::Align::End;
    setBarSides(true);
    connectTransport(wide_t_);
    // The bar is for the mouse: slimmer sliders than the narrow layout's touch-sized ones.
    wide_t_.seek->layout().preferred.h = 30;
    wide_t_.volume->layout().preferred.h = 30;
}

void Player::buildNarrow() {
    narrow_ = &shell_->add<wb::Column>();
    narrow_->layout().stretch = 1;
    auto& header = narrow_->add<wb::Row>();
    header.setSpacing(10).setPadding({16, 14, 16, 6});
    auto& logo = header.add<mp::Icon>("logo", 26);
    logo.layout().crossAlign = wb::Align::Center;
    narrowTitle_ = &header.add<wb::Label>("Library");
    narrowTitle_->setTag("h2");
    narrowTitle_->layout().crossAlign = wb::Align::Center;

    // The page host: the current view, swiped sideways to its neighbours.
    host_ = &narrow_->add<wb::Panel>();
    host_->setTag("page");
    host_->layout().stretch = 1;
    host_->layout().preferred.h = 0;  // what the bars leave, never its content's height
    host_->layout().margin = {16, 6, 16, 8};
    auto& pan = host_->addGesture<wb::PanRecognizer>();
    pan.setDirections(true, false);
    pan.setAcceptsMouse(true);
    pan.panned.connect([this](const wb::PanGesture& g) {
        if (g.state != wb::GestureState::Ended) return;
        const float dx = g.translation.x;
        if (std::abs(dx) < 60 || std::abs(dx) < std::abs(g.translation.y)) return;
        const auto i = static_cast<int>(page_) + (dx < 0 ? 1 : -1);
        if (i >= 0 && i < 3) showPage(static_cast<Page>(i), true);
    });

    // The mini-player: what plays, play and next, a thin progress bar; a tap opens Now Playing.
    mini_ = &narrow_->add<wb::Panel>();
    mini_->setTag("mini");
    mini_->setSpacing(6);
    mini_->layout().margin = {10, 0, 10, 8};
    auto& row = mini_->add<wb::Row>();
    row.setSpacing(10);
    miniCover_ = &row.add<wb::Image>(covers_[kOpeningAlbum], wb::Size{44, 44});
    miniCover_->layout().preferred = wb::Size{44, 44};
    miniCover_->layout().crossAlign = wb::Align::Center;
    auto& titles = row.add<wb::Column>();
    titles.setSpacing(1);
    titles.layout().stretch = 1;
    titles.layout().crossAlign = wb::Align::Center;
    miniTitle_ = &titles.add<wb::Label>("");
    miniTitle_->setTag("strong");
    miniArtist_ = &titles.add<wb::Label>("");
    miniArtist_->setTag("small");
    miniPlay_ = &iconButton(row, "pause", "Pause", "play-small");
    miniPlayIcon_ = static_cast<mp::Icon*>(miniPlay_->children().front().get());
    miniPlay_->onClick([this] { togglePlay(); });
    miniNext_ = &iconButton(row, "next", "Next track");
    miniNext_->onClick([this] {
        playback_.next();
        refresh();
    });
    miniProgress_ = &mini_->add<wb::ProgressBar>();
    miniProgress_->layout().preferred.h = 3;
    auto& tap = mini_->addGesture<wb::TapRecognizer>();
    tap.setAcceptsMouse(true);
    tap.tapped.connect([this](const wb::TapGesture&) { showPage(Page::NowPlaying, true); });

    tabBar_ = &narrow_->add<wb::Panel>();
    tabBar_->setTag("tabbar");
    auto& tabs = tabBar_->add<wb::Row>();
    tabs.setSpacing(4);
    constexpr std::array<std::string_view, 3> kTabIcons{"library", "album", "now-playing"};
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        auto& b = tabs.add<wb::Button>(std::string(i == 2 ? "Playing" : kPageNames[i]));
        tabIcons_[i] = &b.add<mp::Icon>(kTabIcons[i], 22);
        b.setAccessibleName(std::string(kPageNames[i]));
        b.layout().stretch = 1;
        b.onClick([this, i] { showPage(static_cast<Page>(i), true); });
        tabs_[i] = &b;
    }
}

wb::Menu& Player::buildTrackMenu() {
    auto& menu = win_.overlay().add<wb::Menu>();
    const auto selected = [this]() -> std::optional<TrackRef> {
        const std::optional<wb::ItemKey> k = table_->current();
        if (!k || *k >= library_[shownAlbum_].tracks.size()) return std::nullopt;
        return TrackRef{shownAlbum_, static_cast<std::size_t>(*k)};
    };
    menu.addAction("Play now", [this, selected] {
        if (const auto t = selected()) {
            playback_.play(*t);
            startDriver();
            refresh();
        }
    });
    menu.addAction("Play next", [this, selected] {
        if (const auto t = selected()) {
            playback_.playNext(*t);
            postToast("\xE2\x80\x9C" + library_[t->album].tracks[t->track].title + "\xE2\x80\x9D plays next");
            refresh();
        }
    });
    menu.addAction("Add to queue", [this, selected] {
        if (const auto t = selected()) {
            playback_.enqueue(*t);
            postToast("Added \xE2\x80\x9C" + library_[t->album].tracks[t->track].title + "\xE2\x80\x9D to the queue");
            refresh();
        }
    });
    return menu;
}

// --- State ---------------------------------------------------------------------------------

void Player::showPage(Page p, bool animated) {
    // The wide layout shows Library and Album together.
    if (mode_ == LayoutMode::Wide && p == Page::Album) p = Page::Library;
    if (p == page_) return;
    const bool forward = static_cast<int>(p) > static_cast<int>(page_);
    page_ = p;
    placePages();
    if (animated && mode_ == LayoutMode::Narrow) {
        wb::Widget* shown = p == Page::Library ? static_cast<wb::Widget*>(libraryPage_)
                            : p == Page::Album ? static_cast<wb::Widget*>(albumPage_)
                                               : static_cast<wb::Widget*>(nowPage_);
        wb::animate(*shown).duration(0.22f).slideFrom(forward ? wb::Edge::Right : wb::Edge::Left, 40).fade(0, 1);
    }
}

void Player::selectAlbum(std::size_t album, bool fromUser) {
    if (album >= library_.size()) return;
    syncing_ = true;
    wb::ItemSelection s;
    s.add(album, album);
    grid_->setSelection(std::move(s));
    grid_->setCurrent(album);
    grid_->scrollToIndex(album);
    syncing_ = false;
    showAlbum(album);
    if (fromUser && mode_ == LayoutMode::Narrow) showPage(Page::Album, true);
}

void Player::showAlbum(std::size_t album) {
    shownAlbum_ = album;
    const mp::Album& a = library_[album];
    albumCover_->setTexture(covers_[album], {112, 112});
    albumTitle_->setText(a.title);
    albumArtist_->setText(a.artist);
    albumMeta_->setText(std::to_string(a.year) + " \xC2\xB7 " + a.genre);
    albumSummary_->setText(mp::albumSummary(a));
    tracks_->setAlbum(album);
    table_->clearSelection();
    // Fitted now, shown or not: a hidden page keeps the width it shows at, and a new width
    // refits it through the body's resized.
    fitTable();
}

void Player::togglePlay() {
    playback_.toggle();
    if (playback_.playing()) startDriver();
    for (wb::Button* b : {wide_t_.play, narrow_t_.play, miniPlay_})
        if (b->visible() && b->window()) wb::animate(*b).duration(0.16f).scale(0.88f, 1);
    refresh();
}

void Player::toggleLike() {
    const TrackRef t = playback_.current();
    const bool on = !liked_[t.album][t.track];
    liked_[t.album][t.track] = on;
    postToast(on ? "Added to Liked Songs" : "Removed from Liked Songs");
    shownTrack_.reset();  // the like icons
    refresh();
}

void Player::startDriver() {
    // A --frames run advances per frame instead (frame()).
    if (opts_.exitAfter) return;
    shell_->onTick([this](float dt) {
        if (playback_.advance(static_cast<double>(dt))) refresh();
        return playback_.animating();
    });
}

void Player::postToast(std::string text) {
    lastToast_ = text;
    ++toasts_;
    // Short on a phone, where the toast covers the tab bar while it shows.
    const double seconds = mode_ == LayoutMode::Narrow ? 2.0 : 3.0;
    wb::notify(win_, std::move(text), {.kind = wb::ToastKind::Success, .seconds = seconds});
}

void Player::onShellResized() {
    const float width = shell_->bounds().w;
    if (!(width > 0)) return;
    const LayoutMode want = mp::layoutFor(width);
    if (want != mode_) {
        mode_ = want;
        if (mode_ == LayoutMode::Wide && page_ == Page::Album) page_ = Page::Library;
        placePages();
        fitAlbum();  // the middle column may show again at the width it had
        fitGrid();   // the cell gap follows the layout
    }
    if (mode_ == LayoutMode::Wide)
        right_->setVisible(mp::showsNowPlayingPanel(width) && page_ != Page::NowPlaying, wb::Transition::Immediate);
    // A narrow wide window keeps the bar's mute button and drops its volume slider.
    const bool volume = width >= kBarVolumeFrom;
    if (wide_t_.volume->visible() != volume) {
        wide_t_.volume->setVisible(volume, wb::Transition::Immediate);
        setBarSides(volume);
    }
}

void Player::fitAlbum() {
    const bool roomy = mode_ == LayoutMode::Wide && center_->bounds().w >= kRoomyAlbum;
    if (roomy != roomy_) {
        roomy_ = roomy;
        placeAlbum();
    }
}

void Player::fitNowPlaying() {
    // The cover's box no taller than it is wide: no empty band around the art.
    const float side = std::floor(nowPage_->bounds().w);
    if (side > 0 && std::as_const(*npCover_).layout().maxSize.h != side) npCover_->layout().maxSize.h = side;
}

void Player::placePages() {
    const auto moveTo = [](wb::Widget& w, wb::Widget& parent, std::size_t index) {
        if (w.parent() != &parent || parent.indexOf(w) != index) w.moveTo(parent, index);
    };
    const auto show = [](wb::Widget& w, bool on) {
        if (w.visible() != on) w.setVisible(on, wb::Transition::Immediate);
    };
    const bool wide = mode_ == LayoutMode::Wide;
    show(*wide_, wide);
    show(*narrow_, !wide);
    if (wide) {
        moveTo(*libraryPage_, *center_, 0);
        moveTo(*albumPage_, *center_, 1);
        const bool np = page_ == Page::NowPlaying;
        if (np) moveTo(*nowPage_, *center_, 2);
        else moveTo(*nowPage_, *right_, 0);
        show(*libraryPage_, !np);
        show(*albumPage_, !np);
        show(*nowPage_, true);
        show(*right_, !np && mp::showsNowPlayingPanel(shell_->bounds().w > 0 ? shell_->bounds().w
                                                                               : win_.size().w / ctx_.userScale()));
        albumPage_->layout().preferred.h = roomy_ ? 290.f : 340.f;
        albumPage_->layout().stretch = 0;
        libraryPage_->layout().preferred.h = 0;
        libraryPage_->layout().stretch = 1;
        nowPage_->layout().stretch = 1;
        nowPage_->layout().preferred.h = 0;
        nowPage_->layout().maxSize.w = np ? 560 : std::numeric_limits<float>::infinity();
        nowPage_->layout().crossAlign = np ? wb::Align::Center : wb::Align::Fill;
        show(*narrowControls_, false);
        show(*upNext_, true);
        table_->body().setRowHeight(36);
        for (std::size_t i = 0; i < nav_.size(); ++i) {
            const bool on = (i == 0) == !np;
            nav_[i]->setTag(on ? "nav-on" : "nav");
            navIcons_[i]->setTag(std::string(i == 0 ? "library" : "now-playing") + (on ? "-on" : ""));
        }
    } else {
        if (roomy_) {
            roomy_ = false;
            placeAlbum();
        }
        moveTo(*libraryPage_, *host_, 0);
        moveTo(*albumPage_, *host_, 1);
        moveTo(*nowPage_, *host_, 2);
        show(*libraryPage_, page_ == Page::Library);
        show(*albumPage_, page_ == Page::Album);
        show(*nowPage_, page_ == Page::NowPlaying);
        for (wb::Widget* w : {static_cast<wb::Widget*>(libraryPage_), static_cast<wb::Widget*>(albumPage_),
                              static_cast<wb::Widget*>(nowPage_)})
            w->layout().stretch = 1;
        // Each view takes the host's height, whatever its content measures.
        for (wb::Widget* w : {static_cast<wb::Widget*>(libraryPage_), static_cast<wb::Widget*>(albumPage_),
                              static_cast<wb::Widget*>(nowPage_)})
            w->layout().preferred.h = 0;
        nowPage_->layout().maxSize.w = std::numeric_limits<float>::infinity();
        nowPage_->layout().crossAlign = wb::Align::Fill;
        show(*mini_, page_ != Page::NowPlaying);
        show(*narrowControls_, true);
        show(*upNext_, false);
        table_->body().setRowHeight(48);
        narrowTitle_->setText(std::string(kPageNames[static_cast<std::size_t>(page_)]));
        constexpr std::array<std::string_view, 3> kTabIcons{"library", "album", "now-playing"};
        for (std::size_t i = 0; i < tabs_.size(); ++i) {
            const bool on = static_cast<std::size_t>(page_) == i;
            tabs_[i]->setTag(on ? "tab-on" : "tab");
            tabIcons_[i]->setTag(std::string(kTabIcons[i]) + (on ? "-on" : ""));
        }
    }
}

void Player::setBarSides(bool even) {
    // Even sides centre the controls; without the volume slider (a narrow wide window) both
    // sides take only what they need, so the titles keep their room.
    const wb::OptionalFloat w = even ? wb::OptionalFloat(kBarSide) : wb::OptionalFloat(std::nullopt);
    barNow_->layout().preferred.w = w;
    barVolume_->layout().preferred.w = w;
}

void Player::placeAlbum() {
    wb::Widget& to = roomy_ ? static_cast<wb::Widget&>(*albumSide_) : static_cast<wb::Widget&>(*albumHead_);
    if (albumCover_->parent() != &to) albumCover_->moveTo(to, 0);
    if (albumInfo_->parent() != &to) albumInfo_->moveTo(to, 1);
    albumHead_->setVisible(!roomy_, wb::Transition::Immediate);
    albumSide_->setVisible(roomy_, wb::Transition::Immediate);
    albumInfo_->layout().stretch = roomy_ ? 0.f : 1.f;
    const float cover = roomy_ ? 104.f : 112.f;
    albumCover_->layout().preferred = wb::Size{cover, cover};
    if (mode_ == LayoutMode::Wide) albumPage_->layout().preferred.h = roomy_ ? 290.f : 340.f;
}

float Player::minCell() const {
    // Wide enough for the widest album title on one line.
    const wb::Style cell = grid_->theme().resolve("GridCell", "", {});
    float widest = 0;
    for (const mp::Album& a : library_) widest = std::max(widest, textWidth(cell, a.title));
    return std::max(mp::kMinCell, std::ceil(widest + cell.padding.left + cell.padding.right + 8));
}

void Player::fitGrid() {
    const wb::Insets pad = grid_->style().padding;
    const float width = grid_->bounds().w - pad.left - pad.right;
    if (!(width > 0)) return;
    const float gap = mode_ == LayoutMode::Narrow ? mp::kNarrowCellGap : mp::kWideCellGap;
    const wb::Style cell = grid_->theme().resolve("GridCell", "", {});
    const float cellW = mp::gridCellWidth(width, minCell(), gap);
    const float line = textSize(cell, "Ag").h;
    const float cellH = std::floor(cellW - cell.padding.left - cell.padding.right + cell.padding.top + line + 18);
    if (std::abs(grid_->cellSize().w - cellW) > 0.005f || std::abs(grid_->cellSize().h - cellH) > 0.5f)
        grid_->setCellSize({cellW, cellH});
    if (grid_->cellSpacing() != gap) grid_->setCellSpacing(gap);
}

wb::Size Player::textSize(const wb::Style& s, std::string_view text) const {
    const std::string_view family =
        s.fontFamily.empty() ? std::string_view{ctx_.theme().tokens().fontFamily} : std::string_view{s.fontFamily};
    const float scale = ctx_.userScale() * win_.dpiScale();
    return ctx_.textCache().measure(ctx_.fonts(), text, family, s.fontSize, scale, {});
}

float Player::columnNeed(std::size_t column) const {
    // As TableView::fitColumn measures, over every row of the album (not only those shown).
    const wb::Style section = table_->theme().resolve("TableHeader", table_->header().tag(), {}, "section");
    const wb::Style row = table_->theme().resolve("TableRow", "", {});
    float w = textWidth(section, table_->column(column).title);
    const std::size_t model = table_->column(column).modelColumn;
    for (std::size_t r = 0; r < tracks_->rowCount(); ++r) {
        float cw = textWidth(row, tracks_->text(r, model));
        // The title column also fits the playing mark on any row.
        if (tracks_->icon(r, model) || model == TracksModel::kTitle) cw += wb::ItemView::kIconSize + 6;
        w = std::max(w, cw);
    }
    return std::ceil(w + section.padding.left + section.padding.right + 2);
}

void Player::fitTable() {
    const float body = table_->body().bounds().w;
    if (!(body > 0)) return;
    // The columns fill the body exactly (the last one stretches over any fraction left), so the
    // header has no empty section after Time. The vertical scrollbar overlays the rows' right
    // edge: the Time column is wider than its text by the bar's room and centres the times, which
    // keeps them clear of it.
    const float number = columnNeed(0), time = columnNeed(2) + kBarRoom;
    const float title = std::max(columnNeed(1), std::floor(body - number - time));
    const std::array<float, 3> widths{number, title, time};
    for (std::size_t i = 0; i < widths.size(); ++i)
        if (std::abs(table_->column(i).width - widths[i]) > 0.5f) table_->setColumnWidth(i, widths[i]);
}

float Player::timeLabelWidth() {
    // The widest "m:ss" up to "88:88" in the time labels' font, so a ticking time never moves
    // the slider or gets cut.
    const wb::Style s = ctx_.theme().resolve("Label", "time", {});
    float w = 0;
    for (char d = '0'; d <= '9'; ++d) {
        const std::string t{d, d, ':', d, d};
        w = std::max(w, textWidth(s, t));
    }
    return std::ceil(w + s.padding.left + s.padding.right + 2);
}

float Player::volumeFactor() const { return playback_.muted() ? 0.12f : 0.35f + 0.65f * playback_.volume(); }

void Player::refresh() {
    if (!shownTrack_ || !(*shownTrack_ == playback_.current())) refreshTrack();
    refreshPosition();
}

void Player::refreshTrack() {
    const TrackRef t = playback_.current();
    shownTrack_ = t;
    const mp::Album& a = playback_.album();
    const std::string& title = playback_.track().title;
    npCover_->setTexture(covers_[t.album], {160, 160});
    barCover_->setTexture(covers_[t.album], {56, 56});
    miniCover_->setTexture(covers_[t.album], {44, 44});
    for (wb::Label* l : {npTitle_, barTitle_, miniTitle_}) l->setText(title);
    for (wb::Label* l : {npArtist_, barArtist_, miniArtist_}) l->setText(a.artist);
    tracks_->setPlaying(t);
    const std::vector<TrackRef> next = playback_.upNext(upNextRows_.size());
    for (std::size_t i = 0; i < upNextRows_.size(); ++i) {
        const mp::Album& na = library_[next[i].album];
        upNextRows_[i].cover->setTexture(covers_[next[i].album], {40, 40});
        upNextRows_[i].title->setText(na.tracks[next[i].track].title);
        upNextRows_[i].artist->setText(na.artist);
    }
    const bool liked = liked_[t.album][t.track];
    for (Transport* tr : {&wide_t_, &narrow_t_}) {
        tr->likeIcon->setTag(liked ? "heart-on" : "heart");
        tr->like->setAccessibleName(liked ? "Unlike" : "Like");
        tr->seek->setRange(0, static_cast<float>(playback_.duration()));
        tr->total->setText(mp::formatTime(playback_.duration()));
    }
}

void Player::refreshPosition() {
    // The queue changes up next without changing the track.
    const std::vector<TrackRef> next = playback_.upNext(upNextRows_.size());
    for (std::size_t i = 0; i < upNextRows_.size(); ++i) {
        const std::string& title = library_[next[i].album].tracks[next[i].track].title;
        if (upNextRows_[i].title->text() != title) {
            upNextRows_[i].cover->setTexture(covers_[next[i].album], {40, 40});
            upNextRows_[i].title->setText(title);
            upNextRows_[i].artist->setText(library_[next[i].album].artist);
        }
    }
    const bool playing = playback_.playing(), muted = playback_.muted();
    const auto pos = static_cast<float>(playback_.position());
    const std::string elapsed = mp::formatTime(playback_.position());
    // Icons, names and tooltips only when they change (this runs every frame while playing).
    const bool toggled = shownPlaying_ != playing, muteToggled = shownMuted_ != muted;
    shownPlaying_ = playing;
    shownMuted_ = muted;
    for (Transport* tr : {&wide_t_, &narrow_t_}) {
        if (tr->seek->value() != pos) tr->seek->setValue(pos);
        tr->elapsed->setText(elapsed);
        if (toggled) {
            tr->playIcon->setTag(playing ? "pause" : "play");
            tr->play->setAccessibleName(playing ? "Pause" : "Play");
            tr->play->setTooltip(playing ? "Pause" : "Play");
        }
        if (muteToggled) {
            tr->muteIcon->setTag(muted ? "muted" : "volume");
            tr->mute->setAccessibleName(muted ? "Unmute" : "Mute");
            tr->mute->setTooltip(muted ? "Unmute" : "Mute");
        }
        if (tr->volume->value() != playback_.volume()) tr->volume->setValue(playback_.volume());
    }
    if (toggled) {
        miniPlayIcon_->setTag(playing ? "pause" : "play");
        miniPlay_->setAccessibleName(playing ? "Pause" : "Play");
        miniPlay_->setTooltip(playing ? "Pause" : "Play");
    }
    miniProgress_->setValue(static_cast<float>(playback_.position() / playback_.duration()));
    std::array<float, mp::kBands> levels{};
    mp::spectrumAt(library_, playback_.current(), playback_.position(), levels);
    const auto k = static_cast<float>(playback_.energy()) * volumeFactor();
    for (float& v : levels) v *= k;
    spectrum_->setLevels(levels);
}

void Player::frame(std::uint64_t f) {
    bool moved = false;
    while (advanced_ < f) {
        moved = playback_.advance(kFrameStep) || moved;
        ++advanced_;
    }
    if (moved) refresh();
}


}  // namespace media_player::gui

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
        wb::AppOptions{.title = "Auralis - Media player (WidgetBox)", .size = o.narrow ? kNarrowSize : kWideSize}};
    std::string why;
    std::uint64_t frames = 0;
    {
        Player player(app, o);
        std::vector<Step> steps;
        if (o.exitAfter) steps = player.script();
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
                const std::string failed = steps[next].run();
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