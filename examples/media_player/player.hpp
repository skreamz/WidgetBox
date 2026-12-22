// The media player's window (main.cpp builds it and keeps it in step with playback; smoke.cpp
// holds the --exit run's script and checks): the options, the list models, and Player.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/button_group.hpp>
#include <widgetbox/command.hpp>
#include <widgetbox/grid_view.hpp>
#include <widgetbox/hud.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/item_view.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/scroll_area.hpp>
#include <widgetbox/signal.hpp>
#include <widgetbox/table_view.hpp>
#include <widgetbox/theme_file.hpp>
#include <widgetbox/widgets.hpp>

#include "library.hpp"
#include "widgets.hpp"

namespace media_player::gui {

namespace mp = media_player;
using mp::LayoutMode;
using mp::TrackRef;

inline constexpr wb::Size kWideSize{1440, 900}, kNarrowSize{390, 844};
// The smallest window: the narrow (phone) layout's width.
inline constexpr wb::Size kMinSize{kNarrowSize.w, 600};
inline constexpr std::string_view kUsage =
    "usage: widgetbox_media_player [--narrow] [--now-playing] [--sweep] [--frames <n>] [--exit]";
inline constexpr std::uint64_t kLibrarySeed = 11;
inline constexpr int kCoverPixels = 384;
// A --frames run's time step per drawn frame.
inline constexpr double kFrameStep = 1.0 / 60.0;
// The opening state: this album selected, its third track playing, 42% of the way through.
inline constexpr std::size_t kOpeningAlbum = 1, kOpeningTrack = 2;
inline constexpr double kOpeningFraction = 0.42;
// The sidebar's recently played albums.
inline constexpr std::array<std::size_t, 4> kRecent{4, 7, 2, 9};
// Touch-sized: the narrow layout's smallest button, slider or row height.
inline constexpr float kTouchTarget = 44;
// From this width of the wide layout's middle column the album's details sit beside its tracks.
inline constexpr float kRoomyAlbum = 700;
// From this window width the transport bar shows its volume slider.
inline constexpr float kBarVolumeFrom = 900;
// What the vertical scrollbar of a view covers at its right edge (its inset, width and inset).
inline constexpr float kBarRoom = wb::ScrollArea::kBarThickness + 2 * wb::ScrollArea::kBarInset;
// The transport bar's two sides (what plays, the volume) while the volume slider shows.
inline constexpr float kBarSide = 280;
// The --sweep run's widths, in order.
inline constexpr std::array<float, 11> kSweep{1440, 1100, 1079, 721, 720, 719, 500, 390, 719, 720, 1440};

struct Options {
    bool narrow = false, nowPlaying = false, sweep = false, exitAfter = false;
    std::uint64_t frames = 360;
};

enum class Page : std::uint8_t { Library, Album, NowPlaying };
inline constexpr std::array<std::string_view, 3> kPageNames{"Library", "Album", "Now Playing"};

inline wb::Vec2 centreOf(wb::Rect r) { return {r.x + r.w * 0.5f, r.y + r.h * 0.5f}; }

// The album grid's cells: each album's title under its cover.
class AlbumsModel final : public wb::ListModel {
public:
    AlbumsModel(const std::vector<mp::Album>& library, const std::vector<wb::TextureId>& covers)
        : library_(library), covers_(covers) {}
    std::size_t rowCount() const override { return library_.size(); }
    std::string text(std::size_t row, std::size_t) const override {
        return row < library_.size() ? library_[row].title : std::string();
    }
    std::optional<wb::Icon> icon(std::size_t row, std::size_t) const override {
        if (row >= covers_.size()) return std::nullopt;
        return wb::Icon{.texture = covers_[row], .size = {kCoverPixels, kCoverPixels}, .monochrome = false};
    }

private:
    const std::vector<mp::Album>& library_;
    const std::vector<wb::TextureId>& covers_;
};

// The shown album's tracks: the title (model column 0, which names a row for screen readers; the
// track playing has the "now playing" mark before it), the number and the length. The table shows
// the number first.
class TracksModel final : public wb::ListModel {
public:
    static constexpr std::size_t kTitle = 0, kNumber = 1, kTime = 2;
    TracksModel(const std::vector<mp::Album>& library, wb::TextureId playingIcon)
        : library_(library), playingIcon_(playingIcon) {}
    std::size_t rowCount() const override { return library_[album_].tracks.size(); }
    std::string text(std::size_t row, std::size_t column) const override {
        const std::vector<mp::Track>& tracks = library_[album_].tracks;
        if (row >= tracks.size()) return {};
        switch (column) {
        case kTitle: return tracks[row].title;
        case kNumber: return std::to_string(row + 1);
        case kTime: return mp::formatTime(tracks[row].seconds);
        default: return {};
        }
    }
    std::optional<wb::Icon> icon(std::size_t row, std::size_t column) const override {
        if (column != kTitle || !playing(row)) return std::nullopt;
        return wb::Icon{.texture = playingIcon_, .size = {16, 16}, .monochrome = true};
    }
    std::size_t album() const { return album_; }
    void setAlbum(std::size_t album) {
        if (album == album_ || album >= library_.size()) return;
        album_ = album;
        reset.emit();
    }
    void setPlaying(TrackRef t) {
        if (t == playing_) return;
        const TrackRef old = playing_;
        playing_ = t;
        if (old.album == album_) rowsChanged.emit(old.track, 1);
        if (t.album == album_) rowsChanged.emit(t.track, 1);
    }

private:
    bool playing(std::size_t row) const { return playing_.album == album_ && playing_.track == row; }

    const std::vector<mp::Album>& library_;
    wb::TextureId playingIcon_;
    std::size_t album_ = 0;
    TrackRef playing_{std::numeric_limits<std::size_t>::max(), 0};
};

// The transport controls: one set in the wide layout's bar, one on the narrow Now Playing view.
struct Transport {
    wb::Button *like = nullptr, *previous = nullptr, *play = nullptr, *next = nullptr, *mute = nullptr;
    mp::Icon *likeIcon = nullptr, *playIcon = nullptr, *muteIcon = nullptr;
    wb::Slider *seek = nullptr, *volume = nullptr;
    wb::Counter *elapsed = nullptr, *total = nullptr;  // m:ss
};

// One step of the --exit run: it acts (queued input, a resize) and checks what the previous
// steps left; it returns why it failed, or nothing.
struct Step {
    std::string name;
    std::function<std::string()> run;
};

// The window's in-process tests (tests/examples/media_player/gui_*.cpp) reach its state through
// this, as the --exit run's steps do from inside.
struct PlayerTest;

// The whole window. Built after the App and destroyed before it; connections to `this` go first.
class Player {
    friend struct PlayerTest;

public:
    Player(wb::App& app, const Options& o);
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    // A --frames run, after each drawn frame: advances playback a fixed step per frame up to f.
    void frame(std::uint64_t f);
    // The --exit run's steps, and what it checks at the end.
    std::vector<Step> script();
    // After each step: remembers the playback and the frames advanced, for the replay check.
    void snapshot() { snap_ = {playback_, advanced_}; }
    std::string checkEnd() const;

private:
    // Building.
    void makeArt();
    void buildWide();
    void buildNarrow();
    void buildLibraryPage();
    void buildAlbumPage();
    void buildNowPlayingPage();
    wb::Button& iconButton(wb::Widget& parent, std::string_view icon, std::string name, std::string_view tag = "icon");
    void buildTransportButtons(wb::Widget& parent, Transport& t, bool withLike);
    void buildSeekRow(wb::Widget& parent, Transport& t);
    void buildVolume(wb::Widget& parent, Transport& t);
    void connectTransport(Transport& t);
    wb::Menu& buildTrackMenu();

    // State.
    void showPage(Page p, bool animated);
    void selectAlbum(std::size_t album, bool fromUser);
    void showAlbum(std::size_t album);
    void togglePlay();
    void setLiked(bool on);
    void startDriver();
    void postToast(std::string text);
    // On the shell's resized: the layout mode and the pages' places, the now-playing panel and
    // the transport bar's volume slider for the window's width.
    void onShellResized();
    // The album card's cover and details beside its tracks when the middle column is roomy.
    void fitAlbum();
    void placePages();
    void placeAlbum();
    void setBarSides(bool even);
    // Hand-fitted until GridView sizes its own cells (gap 35) and TableColumn has FitContent and
    // Stretch (gap 36), batch 8.
    void fitGrid();
    float minCell() const;
    void fitTable();
    void fitNowPlaying();
    // What the player shows: the track (cover, titles, the table's playing row, up next, the like
    // and play icons) when it changed, then the position, the times and the spectrum.
    void refresh();
    void refreshTrack();
    void refreshPosition();
    float volumeFactor() const;

    // The width a table column needs for its title and every row.
    float columnNeed(std::size_t column) const;

    // The --exit run.
    void pointer(wb::PointerAction a, wb::Vec2 p, wb::PointerType type, double dt = 0);
    void click(wb::Vec2 p);
    void click(const wb::Widget& w) { click(centreOf(w.bounds())); }
    void clickSlider(const wb::Slider& s, float fraction);
    void settle();
    void longPress(wb::Vec2 p);
    void swipe(float dx);
    void resizeWindow(wb::Size s);
    const wb::ViewItem* itemAt(const wb::ItemView& view, std::size_t index) const;
    wb::MenuItem* menuItem(std::string_view text) const;
    std::string checkOpening() const;
    std::string checkLayout() const;
    std::string checkFit() const;
    // Changes the font scale both ways an app can, and checks that the columns and cells follow.
    std::string checkFontScale();
    std::vector<Step> narrowTour();
    std::vector<Step> wideTour();
    Transport& visibleTransport() { return mode_ == LayoutMode::Wide ? wide_t_ : narrow_t_; }

    wb::App& app_;
    wb::Context& ctx_;
    wb::Window& win_;
    const Options opts_;
    wb::ThemeFile* theme_ = nullptr;
    const std::vector<mp::Album> library_ = mp::makeLibrary(kLibrarySeed);
    std::vector<wb::TextureId> covers_;
    wb::TextureId playingIcon_ = wb::TextureId::Invalid;
    mp::Playback playback_;
    // The frames a --frames run advanced, and the replay snapshot.
    std::uint64_t advanced_ = 0;
    struct Snapshot {
        mp::Playback playback;
        std::uint64_t advanced;
    };
    Snapshot snap_;
    std::vector<std::vector<bool>> liked_;

    LayoutMode mode_ = LayoutMode::Wide;
    Page page_ = Page::Library;
    std::size_t shownAlbum_ = kOpeningAlbum;
    bool syncing_ = false;
    std::optional<TrackRef> shownTrack_;
    std::optional<bool> shownPlaying_, shownMuted_;
    std::size_t toasts_ = 0, expectedToasts_ = 0;
    std::string lastToast_;

    std::shared_ptr<AlbumsModel> albums_;
    std::shared_ptr<TracksModel> tracks_;

    wb::Column* shell_ = nullptr;
    // Wide.
    wb::Column* wide_ = nullptr;
    wb::Panel *sidebar_ = nullptr, *right_ = nullptr, *transportBar_ = nullptr;
    wb::Column* center_ = nullptr;
    // The sidebar's pages: checkable buttons, one checked (the page shown).
    std::array<wb::Button*, 2> nav_{};
    std::array<mp::Icon*, 2> navIcons_{};
    wb::ButtonGroup navGroup_;
    wb::Image* barCover_ = nullptr;
    wb::Widget *barNow_ = nullptr, *barControls_ = nullptr, *barVolume_ = nullptr;
    wb::Label *barTitle_ = nullptr, *barArtist_ = nullptr;
    Transport wide_t_;
    // Narrow.
    wb::Column* narrow_ = nullptr;
    wb::Label* narrowTitle_ = nullptr;
    wb::Panel *host_ = nullptr, *mini_ = nullptr, *tabBar_ = nullptr;
    // The tab bar's pages, as the sidebar's.
    std::array<wb::Button*, 3> tabs_{};
    std::array<mp::Icon*, 3> tabIcons_{};
    wb::ButtonGroup tabGroup_;
    wb::Image* miniCover_ = nullptr;
    wb::Label *miniTitle_ = nullptr, *miniArtist_ = nullptr;
    wb::Button *miniPlay_ = nullptr, *miniNext_ = nullptr;
    mp::Icon* miniPlayIcon_ = nullptr;
    wb::ProgressBar* miniProgress_ = nullptr;
    Transport narrow_t_;
    wb::Column* narrowControls_ = nullptr;
    // The pages, moved between the layouts.
    wb::Column *libraryPage_ = nullptr, *nowPage_ = nullptr;
    wb::Panel* albumPage_ = nullptr;
    wb::Label* libraryCount_ = nullptr;
    wb::GridView* grid_ = nullptr;
    wb::Image* albumCover_ = nullptr;
    wb::Row* albumHead_ = nullptr;
    wb::Column *albumSide_ = nullptr, *albumInfo_ = nullptr;
    bool roomy_ = false;
    wb::Label *albumTitle_ = nullptr, *albumArtist_ = nullptr, *albumMeta_ = nullptr, *albumSummary_ = nullptr;
    wb::Button* albumPlay_ = nullptr;
    wb::TableView* table_ = nullptr;
    wb::Menu* trackMenu_ = nullptr;
    wb::Image* npCover_ = nullptr;
    wb::Label *npTitle_ = nullptr, *npArtist_ = nullptr;
    mp::Spectrum* spectrum_ = nullptr;
    wb::Column* upNext_ = nullptr;
    struct UpNextRow {
        wb::Image* cover = nullptr;
        wb::Label *title = nullptr, *artist = nullptr;
    };
    std::array<UpNextRow, 3> upNextRows_{};

    std::vector<wb::ScopedConnection> conns_;
    // F11 toggles fullscreen, Escape leaves it.
    wb::KeyBinding fullscreenKey_, leaveFullscreenKey_;
};


}  // namespace media_player::gui
