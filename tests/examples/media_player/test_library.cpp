// The media player example's core (examples/media_player/library.cpp): the invented library, the
// cover art, the layout rule, the playback clock and the spectrum.
#include <array>
#include <cmath>
#include <cstddef>
#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "library.hpp"

using namespace media_player;

TEST_CASE("media player: the library is the same for a seed and well formed") {
    const std::vector<Album> a = makeLibrary(11), b = makeLibrary(11), c = makeLibrary(12);
    REQUIRE(a.size() == kAlbums);
    std::set<std::string> titles;
    bool differs = false;
    for (std::size_t i = 0; i < kAlbums; ++i) {
        const Album& x = a[i];
        CHECK(titles.insert(x.title).second);
        CHECK_FALSE(x.artist.empty());
        CHECK(x.year >= 2000);
        CHECK(x.tracks.size() >= kMinTracks);
        CHECK(x.tracks.size() <= kMaxTracks);
        std::set<std::string> names;
        for (std::size_t t = 0; t < x.tracks.size(); ++t) {
            const Track& tr = x.tracks[t];
            CHECK(names.insert(tr.title).second);
            CHECK(tr.title.size() <= kMaxTitleChars);
            const bool closer = t + 1 == x.tracks.size() && tr.seconds == kLongSeconds;
            CHECK((closer || (tr.seconds >= kMinSeconds && tr.seconds <= kMaxSeconds)));
            CHECK(tr.title == b[i].tracks[t].title);
            CHECK(tr.seconds == b[i].tracks[t].seconds);
        }
        // The fixed table: the same names for any seed; the tracks follow the seed.
        CHECK(c[i].title == x.title);
        differs = differs || c[i].tracks.size() != x.tracks.size() || c[i].tracks[0].title != x.tracks[0].title;
    }
    CHECK(differs);
}

TEST_CASE("media player: times and summaries") {
    CHECK(formatTime(0) == "0:00");
    CHECK(formatTime(-5) == "0:00");
    CHECK(formatTime(std::nan("")) == "0:00");
    CHECK(formatTime(59.99) == "0:59");
    CHECK(formatTime(61) == "1:01");
    CHECK(formatTime(10 * 60 + 41) == "10:41");
    CHECK(formatTime(3600 + 62) == "1:01:02");
    Album a;
    a.tracks = {{"One", 100}, {"Two", 200}};
    CHECK(albumSeconds(a) == 300);
    CHECK(albumSummary(a) == "2 songs, 5 min");
}

TEST_CASE("media player: covers are deterministic, varied and rounded") {
    const std::vector<Album> lib = makeLibrary(11);
    constexpr int n = 64;
    const std::vector<std::byte> one = coverPixels(lib[0], n, 8), again = coverPixels(lib[0], n, 8),
                                 other = coverPixels(lib[1], n, 8);
    REQUIRE(one.size() == static_cast<std::size_t>(n * n * 4));
    CHECK(one == again);
    CHECK(one != other);
    // The corner is transparent, the centre opaque, and the picture is not one colour.
    CHECK(one[3] == std::byte{0});
    const std::size_t centre = (static_cast<std::size_t>(n / 2) * n + n / 2) * 4;
    CHECK(one[centre + 3] == std::byte{255});
    std::set<int> reds;
    for (std::size_t i = 0; i < one.size(); i += 4) reds.insert(static_cast<int>(one[i]));
    CHECK(reds.size() > 20);
    CHECK(coverPixels(lib[0], 0, 8).empty());
    // Every motif draws.
    std::set<CoverMotif> motifs;
    for (const Album& a : lib) motifs.insert(a.motif);
    CHECK(motifs.size() == kMotifs);
}

TEST_CASE("media player: the layout rule") {
    CHECK(layoutFor(390) == LayoutMode::Narrow);
    CHECK(layoutFor(kNarrowBelow - 0.5f) == LayoutMode::Narrow);
    CHECK(layoutFor(kNarrowBelow) == LayoutMode::Wide);
    CHECK(layoutFor(1440) == LayoutMode::Wide);
    CHECK_FALSE(showsNowPlayingPanel(kNowPlayingPanelFrom - 1));
    CHECK(showsNowPlayingPanel(kNowPlayingPanelFrom));
    CHECK(std::string(layoutName(LayoutMode::Narrow)) == "narrow");
    // The grid: whole columns of at least the minimum cell, filling the width.
    CHECK(gridColumns(354, 150, 12) == 2);
    CHECK(gridColumns(100, 150, 12) == 1);
    CHECK(gridColumns(0, 150, 12) == 1);
    CHECK(gridColumns(800, 150, 14) == 4);
    CHECK(gridColumns(800, 140, 14) == 5);
    CHECK(gridColumns(808, 0, 14) == 1);
    for (const float w : {120.f, 354.f, 500.f, 808.f, 1000.f}) {
        for (const float gap : {kNarrowCellGap, kWideCellGap}) {
            const int n = gridColumns(w, kMinCell, gap);
            const float cell = gridCellWidth(w, kMinCell, gap);
            CHECK(static_cast<float>(n) * cell + static_cast<float>(n - 1) * gap <= w + 0.001f);
            // The cells fill the width: the right margin equals the left.
            if (w >= kMinCell) CHECK(static_cast<float>(n) * cell + static_cast<float>(n - 1) * gap >= w - 0.02f * static_cast<float>(n));
            if (w >= kMinCell) CHECK(cell >= kMinCell);
            // One more column would not fit.
            CHECK(static_cast<float>(n + 1) * kMinCell + static_cast<float>(n) * gap > w);
        }
    }
}

TEST_CASE("media player: playback advances, crosses track ends and follows the queue") {
    const std::vector<Album> lib = makeLibrary(11);
    Playback p(lib, {0, 0}, 10);
    CHECK(p.playing());
    CHECK(p.position() == doctest::Approx(10));
    CHECK(p.advance(0.5));
    CHECK(p.position() == doctest::Approx(10.5));
    CHECK_FALSE(p.advance(0));
    CHECK_FALSE(p.advance(std::nan("")));

    // Paused: the position holds while the energy falls to rest, then nothing moves.
    p.setPlaying(false);
    CHECK(p.advance(0.1));
    CHECK(p.position() == doctest::Approx(10.5));
    CHECK(p.energy() < 1);
    for (int i = 0; i < 100; ++i) p.advance(0.1);
    CHECK(p.energy() == 0);
    CHECK_FALSE(p.animating());
    CHECK_FALSE(p.advance(0.1));
    p.setPlaying(true);

    // Across the end: the next track of the album.
    p.seek(p.duration() - 0.25);
    p.advance(0.5);
    CHECK(p.current() == TrackRef{0, 1});
    CHECK(p.position() == doctest::Approx(0.25));
    CHECK(p.trackChanges() == 1);

    // The queue comes first; previous restarts past 3 s, else goes back.
    p.enqueue({3, 4});
    p.playNext({2, 1});
    const std::vector<TrackRef> up = p.upNext(4);
    REQUIRE(up.size() == 4);
    CHECK(up[0] == TrackRef{2, 1});
    CHECK(up[1] == TrackRef{3, 4});
    CHECK(up[2] == TrackRef{0, 2});
    p.next();
    CHECK(p.current() == TrackRef{2, 1});
    p.next();
    CHECK(p.current() == TrackRef{3, 4});
    CHECK(p.queue().empty());
    p.seek(30);
    p.previous();
    CHECK(p.current() == TrackRef{3, 4});
    CHECK(p.position() == 0);
    p.previous();
    CHECK(p.current() == TrackRef{3, 3});

    // The album's last track goes on to the next album; the last album wraps to the first.
    p.play({kAlbums - 1, lib[kAlbums - 1].tracks.size() - 1});
    p.next();
    CHECK(p.current() == TrackRef{0, 0});
    p.previous();
    CHECK(p.current() == TrackRef{kAlbums - 1, lib[kAlbums - 1].tracks.size() - 1});

    // Seeks and volumes are clamped.
    p.seek(-4);
    CHECK(p.position() == 0);
    p.seek(1e9);
    CHECK(p.position() < p.duration());
    p.setVolume(3);
    CHECK(p.volume() == 1);
    p.setVolume(std::nanf(""));
    CHECK(p.volume() == 1);
}

TEST_CASE("media player: fixed steps replay exactly") {
    const std::vector<Album> lib = makeLibrary(11);
    Playback a(lib, {1, 2}, 100), b(lib, {1, 2}, 100);
    for (int i = 0; i < 20000; ++i) a.advance(1.0 / 60.0);
    for (int i = 0; i < 20000; ++i) b.advance(1.0 / 60.0);
    CHECK(a.current() == b.current());
    CHECK(a.position() == b.position());
    CHECK(a.trackChanges() > 0);
}

TEST_CASE("media player: the spectrum is a function of the track and the position") {
    const std::vector<Album> lib = makeLibrary(11);
    std::array<float, kBands> x{}, y{}, z{}, w{};
    spectrumAt(lib, {1, 2}, 42.5, x);
    spectrumAt(lib, {1, 2}, 42.5, y);
    spectrumAt(lib, {1, 2}, 43.5, z);
    spectrumAt(lib, {1, 3}, 42.5, w);
    CHECK(x == y);
    CHECK(x != z);
    CHECK(x != w);
    for (const float v : x) {
        CHECK(v >= 0);
        CHECK(v <= 1);
    }
    std::array<float, kBands> none{};
    none.fill(1);
    spectrumAt(lib, {kAlbums, 0}, 1, none);
    for (const float v : none) CHECK(v == 0);
}
