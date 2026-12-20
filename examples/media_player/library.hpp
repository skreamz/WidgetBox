// The media player's GPU-free core: the invented music library (a fixed table of albums with
// seeded track titles and lengths), the generated cover art, the layout rule (narrow or wide by
// the window's width), the simulated playback clock and the fake spectrum. Nothing here draws or
// reads a file; tests/examples/media_player checks it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <vector>

#include <widgetbox/color.hpp>

namespace media_player {

// --- The library ---------------------------------------------------------------------------

struct Track {
    std::string title;
    int seconds = 0;
};

// How an album's cover is drawn: a two-colour gradient with one of these motifs over it.
enum class CoverMotif : std::uint8_t { Sun, Rings, Stripes, Grid, Waves, Peaks };
inline constexpr std::size_t kMotifs = 6;

struct Album {
    std::string title, artist, genre;
    int year = 0;
    std::vector<Track> tracks;
    // The cover: the gradient's two colours, the motif's colour, the motif and its seed.
    wb::Color from, to, ink;
    CoverMotif motif = CoverMotif::Sun;
    std::uint64_t seed = 0;
};

inline constexpr std::size_t kAlbums = 12;
inline constexpr std::size_t kMinTracks = 8, kMaxTracks = 11;
// The longest track title, in characters (they fit a phone's mini-player).
inline constexpr std::size_t kMaxTitleChars = 22;
// Track lengths: kMinSeconds to kMaxSeconds, plus one long closing track on some albums.
inline constexpr int kMinSeconds = 2 * 60 + 5, kMaxSeconds = 5 * 60 + 50, kLongSeconds = 10 * 60 + 41;

// The whole library for a seed: the album table (titles, artists, years, genres and cover
// colours are fixed), with track titles and lengths drawn from the seed. The same seed gives the
// same library.
std::vector<Album> makeLibrary(std::uint64_t seed);
// The album's running time in seconds.
int albumSeconds(const Album& a);

// "m:ss" for a time in seconds (floored; negative and NaN give "0:00"); "h:mm:ss" from an hour.
std::string formatTime(double seconds);
// "10 songs, 41 min" for an album.
std::string albumSummary(const Album& a);

// --- Cover art -----------------------------------------------------------------------------

// The album's cover as size x size RGBA8 pixels (straight alpha, sRGB), with rounded corners of
// `radius` pixels (transparent outside them). Deterministic for the album.
std::vector<std::byte> coverPixels(const Album& a, int size, float radius);

// --- Layout --------------------------------------------------------------------------------

// Below kNarrowBelow layout units of window width the player uses its narrow (phone) layout: a
// bottom tab bar, one view at a time and a mini-player. From it, the wide one: a sidebar, the
// album grid and the now-playing panel, which shows from kNowPlayingPanelFrom (in between, the
// transport bar alone shows what is playing).
inline constexpr float kNarrowBelow = 720, kNowPlayingPanelFrom = 1080;
enum class LayoutMode : std::uint8_t { Narrow, Wide };
LayoutMode layoutFor(float width);
bool showsNowPlayingPanel(float width);
const char* layoutName(LayoutMode m);
// The album grid's columns for a width (inside its padding): as many cells of at least minCell
// as fit with `gap` between them, at least one; and the cell width that then fills the width
// (to within 0.01 of a unit per cell).
// The player's minimum is the larger of kMinCell and its widest album title in a cell.
inline constexpr float kMinCell = 140, kNarrowCellGap = 12, kWideCellGap = 14;
int gridColumns(float width, float minCell, float gap);
float gridCellWidth(float width, float minCell, float gap);

// --- Playback ------------------------------------------------------------------------------

struct TrackRef {
    std::size_t album = 0, track = 0;
    friend bool operator==(const TrackRef&, const TrackRef&) = default;
};

// The simulated player: the current track and position, play or pause, the queue ("up next"),
// the volume and the spectrum's energy (easing to 1 while playing and to 0 while paused, so the
// bars rise and fall). advance() moves it on by a time step; nothing here reads a clock. At a
// track's end it goes to the first queued track, else the album's next track, else the next
// album's first.
class Playback {
public:
    // Energy per second the spectrum gains while playing and loses while paused.
    static constexpr double kEnergyRate = 3.5;

    Playback(const std::vector<Album>& library, TrackRef start, double position);

    const TrackRef& current() const { return current_; }
    const Track& track() const;
    const Album& album() const;
    double position() const { return position_; }
    double duration() const;
    bool playing() const { return playing_; }
    double energy() const { return energy_; }
    float volume() const { return volume_; }
    bool muted() const { return muted_; }
    const std::deque<TrackRef>& queue() const { return queue_; }
    // How many times a track ended and the next one started.
    std::uint64_t trackChanges() const { return changes_; }

    void setPlaying(bool on) { playing_ = on; }
    void toggle() { playing_ = !playing_; }
    // Clamped to [0, duration).
    void seek(double seconds);
    // Starts `t` from its beginning, playing.
    void play(TrackRef t);
    // The next track (the queue first); previous() restarts the track past 3 s, else goes back one.
    void next();
    void previous();
    void enqueue(TrackRef t) { queue_.push_back(t); }
    void playNext(TrackRef t) { queue_.push_front(t); }
    void setVolume(float v);
    void setMuted(bool on) { muted_ = on; }
    // The tracks after the current one, queue first, then the album order: up to `n`.
    std::vector<TrackRef> upNext(std::size_t n) const;

    // Moves on by `dt` seconds (non-positive or NaN: nothing): the position while playing, across
    // track ends, and the energy. Returns whether anything changed.
    bool advance(double dt);
    // Whether advance() still has something to move (playing, or the energy not yet at rest).
    bool animating() const { return playing_ || energy_ > 0; }

private:
    TrackRef following(TrackRef t) const;

    const std::vector<Album>* library_;
    TrackRef current_;
    double position_ = 0, energy_ = 0;
    bool playing_ = true, muted_ = false;
    float volume_ = 0.7f;
    std::deque<TrackRef> queue_;
    std::uint64_t changes_ = 0;
};

// --- The fake spectrum ---------------------------------------------------------------------

inline constexpr std::size_t kBands = 28;
// The bar heights (0 to 1) of track `t`'s spectrum at `position` seconds: a function of the two
// only (seeded noise per band, interpolated between 12 frames a second, with a beat on the low
// bands at a tempo drawn from the track), so the same moment always looks the same.
void spectrumAt(const std::vector<Album>& library, TrackRef t, double position, std::span<float, kBands> out);

}  // namespace media_player
