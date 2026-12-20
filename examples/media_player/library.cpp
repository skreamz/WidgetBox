#include "library.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <stdexcept>
#include <string_view>

namespace media_player {

namespace {

// splitmix64: the seeded generator behind every made-up value.
std::uint64_t mix(std::uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

class Rng {
public:
    explicit Rng(std::uint64_t seed) : state_(mix(seed)) {}
    std::uint64_t next() { return state_ = mix(state_); }
    // [0, n)
    std::size_t below(std::size_t n) { return static_cast<std::size_t>(next() % n); }
    // [lo, hi]
    int between(int lo, int hi) { return lo + static_cast<int>(next() % static_cast<std::uint64_t>(hi - lo + 1)); }
    // [0, 1)
    double unit() { return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0); }

private:
    std::uint64_t state_;
};

double hashUnit(std::uint64_t a, std::uint64_t b, std::uint64_t c) {
    return static_cast<double>(mix(mix(a ^ mix(b)) ^ mix(c * 0x632BE59BD9B4E019ull)) >> 11) *
           (1.0 / 9007199254740992.0);
}

struct AlbumSpec {
    std::string_view title, artist, genre;
    int year;
    std::uint32_t from, to, ink;
    CoverMotif motif;
};

// Every name is made up for this example.
constexpr std::array<AlbumSpec, kAlbums> kAlbumTable{{
    {"Glasshouse Weather", "The Quiet Orchards", "Indie folk", 2024, 0x2B5876FF, 0x4E4376FF, 0xF6D365FF, CoverMotif::Sun},
    {"Neon Tidewater", "Mira Castellane", "Synth-pop", 2025, 0xFF5F6DFF, 0x5B2A86FF, 0xFFE29FFF, CoverMotif::Waves},
    {"Low Orbit Lullaby", "Hollow Pines Radio", "Ambient", 2023, 0x0F2027FF, 0x2C5364FF, 0x9FE6E0FF, CoverMotif::Rings},
    {"Salt and Static", "Oriel Banks", "Alt rock", 2022, 0xD38312FF, 0xA83279FF, 0x1B1B2FFF, CoverMotif::Stripes},
    {"Copper Skies", "Anouk Delahaye", "Jazz", 2021, 0xB24592FF, 0xF15F79FF, 0xFFF1D6FF, CoverMotif::Peaks},
    {"Moonfield Notes", "Brass Satellite Club", "Funk", 2025, 0x1D976CFF, 0x2C3E50FF, 0xFFD166FF, CoverMotif::Grid},
    {"Paper Kestrel", "Tamsin Okoro-Reyes", "Soul", 2024, 0xEECDA3FF, 0xEF629FFF, 0x3A1C32FF, CoverMotif::Sun},
    {"Night Cartography", "Lumen Driftwood", "Post-rock", 2020, 0x141E30FF, 0x35577DFF, 0xE8EEF7FF, CoverMotif::Peaks},
    {"Ferrous Gardens", "Kobalt Fennel", "Electronic", 2023, 0x00B4DBFF, 0x0083B0FF, 0xFF4E8AFF, CoverMotif::Rings},
    {"Weathervane Hymns", "Ashgrove Parlour", "Chamber pop", 2019, 0x83A4D4FF, 0xB6FBFFFF, 0x2D3561FF, CoverMotif::Stripes},
    {"Polaroid Tides", "Sable Okafor", "R&B", 2025, 0xF7971EFF, 0xFFD200FF, 0x6A1B4DFF, CoverMotif::Waves},
    {"Quartz Avenue", "Nightjar Telegraph", "Shoegaze", 2022, 0x834D9BFF, 0xD04ED6FF, 0xFFE6FAFF, CoverMotif::Grid},
}};

// Track titles: a few shapes over these words (kept to kMaxTitleChars).
constexpr std::array<std::string_view, 24> kAdjectives{
    "Cobalt", "Paper", "Hollow", "Amber", "Northern", "Borrowed", "Electric", "Crooked", "Silver", "Restless",
    "Distant", "Folded", "Quiet", "Copper", "Lantern", "Foggy", "Tangled", "Velvet", "Lucky", "Sleepy",
    "Winter", "Sunlit", "Rusted", "Second"};
constexpr std::array<std::string_view, 24> kNouns{
    "Harbour", "Signal", "Orchard", "Satellite", "Ferry", "Postcard", "Lighthouse", "Telegraph", "Meadow",
    "Engine", "Comet", "Staircase", "Tramline", "Kite", "Atlas", "Tangerine", "Switchboard", "Driftwood",
    "Balcony", "Radio", "Weather", "Window", "Island", "Parade"};

std::string trackTitle(Rng& r) {
    const std::string_view a = kAdjectives[r.below(kAdjectives.size())], n = kNouns[r.below(kNouns.size())],
                           m = kNouns[r.below(kNouns.size())];
    switch (r.below(5)) {
    case 0: return std::string(a) + " " + std::string(n);
    case 1: return "The " + std::string(a) + " " + std::string(n);
    case 2: return std::string(n) + " in " + std::string(a);
    case 3: return n == m ? std::string(a) + " " + std::string(n) : std::string(n) + " and " + std::string(m);
    default: return std::string(a) + " " + std::string(n) + " Blues";
    }
}

float clamp01(float v) { return std::clamp(v, 0.f, 1.f); }
float fract(float v) { return v - std::floor(v); }
// Coverage of a shape whose signed distance (negative inside) is `d`, over an edge `aa` wide.
float coverage(float d, float aa) { return clamp01(0.5f - d / aa); }

wb::Color colorOf(std::uint32_t rgba) { return wb::Color::fromHex(rgba); }

}  // namespace

// --- The library ---------------------------------------------------------------------------

std::vector<Album> makeLibrary(std::uint64_t seed) {
    std::vector<Album> out;
    out.reserve(kAlbums);
    for (std::size_t i = 0; i < kAlbums; ++i) {
        const AlbumSpec& s = kAlbumTable[i];
        Album a;
        a.title = s.title;
        a.artist = s.artist;
        a.genre = s.genre;
        a.year = s.year;
        a.from = colorOf(s.from);
        a.to = colorOf(s.to);
        a.ink = colorOf(s.ink);
        a.motif = s.motif;
        a.seed = mix(seed * 1000003u + i);
        Rng r(a.seed);
        const auto count = static_cast<std::size_t>(r.between(static_cast<int>(kMinTracks), static_cast<int>(kMaxTracks)));
        const bool longCloser = r.below(3) == 0;
        while (a.tracks.size() < count) {
            Track t{trackTitle(r), r.between(kMinSeconds, kMaxSeconds)};
            const bool taken = std::ranges::any_of(a.tracks, [&](const Track& o) { return o.title == t.title; });
            if (!taken && t.title.size() <= kMaxTitleChars) a.tracks.push_back(std::move(t));
        }
        if (longCloser) a.tracks.back().seconds = kLongSeconds;
        out.push_back(std::move(a));
    }
    return out;
}

int albumSeconds(const Album& a) {
    int s = 0;
    for (const Track& t : a.tracks) s += t.seconds;
    return s;
}

std::string formatTime(double seconds) {
    if (!(seconds > 0)) seconds = 0;
    const auto total = static_cast<long long>(std::min(seconds, 359999.0));
    char buf[24];
    if (total >= 3600)
        std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", total / 3600, total / 60 % 60, total % 60);
    else
        std::snprintf(buf, sizeof buf, "%lld:%02lld", total / 60, total % 60);
    return buf;
}

std::string albumSummary(const Album& a) {
    const int minutes = (albumSeconds(a) + 30) / 60;
    return std::to_string(a.tracks.size()) + " songs, " + std::to_string(minutes) + " min";
}

// --- Cover art -----------------------------------------------------------------------------

std::vector<std::byte> coverPixels(const Album& a, int size, float radius) {
    if (size <= 0) return {};
    const auto n = static_cast<std::size_t>(size);
    std::vector<std::byte> px(n * n * 4);
    Rng r(a.seed ^ 0xC0FFEEull);
    const float angle = static_cast<float>(r.unit() * std::numbers::pi);
    const float ca = std::cos(angle), sa = std::sin(angle);
    const float cx = 0.3f + 0.4f * static_cast<float>(r.unit()), cy = 0.3f + 0.4f * static_cast<float>(r.unit());
    const float freq = 5.f + 6.f * static_cast<float>(r.unit());
    const float phase = static_cast<float>(r.unit() * 2 * std::numbers::pi);
    std::array<float, 6> peaks{};
    for (float& p : peaks) p = 0.35f + 0.4f * static_cast<float>(r.unit());
    const float aa = 1.5f / static_cast<float>(size);
    const float s = static_cast<float>(size);

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / s, v = (static_cast<float>(y) + 0.5f) / s;
            // The gradient along the album's angle.
            const float t = clamp01(0.5f + ((u - 0.5f) * ca + (v - 0.5f) * sa));
            wb::Color c = wb::lerp(a.from, a.to, t);
            float ink = 0;
            switch (a.motif) {
            case CoverMotif::Sun: {
                // A low sun cut by horizon lines.
                const float d = std::hypot(u - 0.5f, v - cy) - 0.26f;
                ink = coverage(d, aa);
                if (v > cy) {
                    // Gaps that widen toward the bottom of the sun.
                    const float band = fract((v - cy) * 18.f);
                    ink *= 1.f - coverage(band - (v - cy) * 3.f, aa * 18.f);
                }
                break;
            }
            case CoverMotif::Rings: {
                const float d = std::hypot(u - cx, v - cy);
                const float ring = std::abs(fract(d * freq) - 0.5f) - 0.18f;
                ink = coverage(ring / freq, aa) * clamp01(1.2f - d * 1.4f);
                break;
            }
            case CoverMotif::Stripes: {
                const float w = (u * ca - v * sa) * freq;
                const float band = std::abs(fract(w) - 0.5f) - 0.2f;
                ink = coverage(band / freq, aa) * 0.85f;
                break;
            }
            case CoverMotif::Grid: {
                const float g = freq * 1.4f;
                const float dx = fract(u * g) - 0.5f, dy = fract(v * g) - 0.5f;
                const float rr = 0.12f + 0.22f * clamp01(1.f - std::hypot(u - cx, v - cy) * 1.3f);
                ink = coverage((std::hypot(dx, dy) - rr) / g, aa);
                break;
            }
            case CoverMotif::Waves: {
                float best = 1;
                for (int k = 0; k < 5; ++k) {
                    const float base = 0.3f + 0.1f * static_cast<float>(k);
                    const float wy = base + 0.05f * std::sin(u * freq + phase + static_cast<float>(k) * 0.9f);
                    best = std::min(best, std::abs(v - wy) - 0.012f);
                }
                ink = coverage(best, aa);
                break;
            }
            case CoverMotif::Peaks: {
                // Two ridges of mountains, the far one fainter.
                const auto ridge = [&](float off, float height) {
                    const float px6 = u * 5.f;
                    const auto i0 = static_cast<std::size_t>(std::clamp(std::floor(px6), 0.f, 4.f));
                    const float f = px6 - static_cast<float>(i0);
                    const float h = peaks[i0] + (peaks[i0 + 1] - peaks[i0]) * f;
                    return v - (off + (1.f - h) * height);
                };
                const float far = coverage(-ridge(0.38f, 0.35f), aa) * 0.45f;
                const float nearRidge = coverage(-ridge(0.55f, 0.4f), aa);
                ink = std::max(far, nearRidge);
                break;
            }
            }
            c = wb::lerp(c, a.ink, ink);
            // A soft vignette and a little grain.
            const float vig = 1.f - 0.35f * clamp01(std::hypot(u - 0.5f, v - 0.5f) * 1.6f - 0.35f);
            const float grain = 1.f + 0.04f * (static_cast<float>(hashUnit(a.seed, static_cast<std::uint64_t>(x),
                                                                          static_cast<std::uint64_t>(y))) - 0.5f);
            const auto shade = [&](std::uint8_t ch) {
                return static_cast<std::uint8_t>(std::clamp(static_cast<float>(ch) * vig * grain, 0.f, 255.f));
            };
            // The rounded corners.
            const float qx = std::max(std::abs(static_cast<float>(x) + 0.5f - s * 0.5f) - (s * 0.5f - radius), 0.f);
            const float qy = std::max(std::abs(static_cast<float>(y) + 0.5f - s * 0.5f) - (s * 0.5f - radius), 0.f);
            const float alpha = coverage(std::hypot(qx, qy) - radius, 1.5f);
            const std::size_t i = (static_cast<std::size_t>(y) * n + static_cast<std::size_t>(x)) * 4;
            px[i] = std::byte{shade(c.r)};
            px[i + 1] = std::byte{shade(c.g)};
            px[i + 2] = std::byte{shade(c.b)};
            px[i + 3] = std::byte{static_cast<std::uint8_t>(std::lround(alpha * 255.f))};
        }
    }
    return px;
}

// --- Layout --------------------------------------------------------------------------------

LayoutMode layoutFor(float width) { return width < kNarrowBelow ? LayoutMode::Narrow : LayoutMode::Wide; }

bool showsNowPlayingPanel(float width) { return width >= kNowPlayingPanelFrom; }

const char* layoutName(LayoutMode m) { return m == LayoutMode::Narrow ? "narrow" : "wide"; }

int gridColumns(float width, float minCell, float gap) {
    if (!(width > 0) || !(minCell > 0)) return 1;
    if (!(gap >= 0)) gap = 0;
    return std::max(1, static_cast<int>(std::floor((width + gap) / (minCell + gap))));
}

float gridCellWidth(float width, float minCell, float gap) {
    if (!(gap >= 0)) gap = 0;
    const int columns = gridColumns(width, minCell, gap);
    // The whole width (less a hair, so the grid's own floor of the column count still finds
    // them all): the right margin then equals the left.
    return std::max(1.f, (width - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns) - 0.01f);
}

// --- Playback ------------------------------------------------------------------------------

Playback::Playback(const std::vector<Album>& library, TrackRef start, double position)
    : library_(&library), current_(start) {
    if (library.empty()) throw std::invalid_argument("the library is empty");
    if (current_.album >= library.size()) current_.album = 0;
    if (current_.track >= library[current_.album].tracks.size()) current_.track = 0;
    seek(position);
    energy_ = 1;
}

const Album& Playback::album() const { return (*library_)[current_.album]; }
const Track& Playback::track() const { return album().tracks[current_.track]; }
double Playback::duration() const { return static_cast<double>(track().seconds); }

void Playback::seek(double seconds) {
    if (!(seconds > 0)) seconds = 0;
    position_ = std::min(seconds, std::nextafter(duration(), 0.0));
}

void Playback::play(TrackRef t) {
    if (t.album >= library_->size() || t.track >= (*library_)[t.album].tracks.size()) return;
    current_ = t;
    position_ = 0;
    playing_ = true;
}

TrackRef Playback::following(TrackRef t) const {
    if (t.track + 1 < (*library_)[t.album].tracks.size()) return {t.album, t.track + 1};
    return {(t.album + 1) % library_->size(), 0};
}

void Playback::next() {
    if (!queue_.empty()) {
        current_ = queue_.front();
        queue_.pop_front();
    } else {
        current_ = following(current_);
    }
    position_ = 0;
}

void Playback::previous() {
    if (position_ > 3) {
        position_ = 0;
        return;
    }
    if (current_.track > 0) {
        --current_.track;
    } else {
        current_.album = (current_.album + library_->size() - 1) % library_->size();
        current_.track = (*library_)[current_.album].tracks.size() - 1;
    }
    position_ = 0;
}

void Playback::setVolume(float v) {
    if (v == v) volume_ = std::clamp(v, 0.f, 1.f);
}

std::vector<TrackRef> Playback::upNext(std::size_t n) const {
    std::vector<TrackRef> out;
    for (std::size_t i = 0; i < queue_.size() && out.size() < n; ++i) out.push_back(queue_[i]);
    TrackRef t = current_;
    while (out.size() < n) {
        t = following(t);
        out.push_back(t);
    }
    return out;
}

bool Playback::advance(double dt) {
    if (!(dt > 0) || !animating()) return false;
    if (playing_) {
        position_ += dt;
        while (position_ >= duration()) {
            const double carry = position_ - duration();
            next();
            position_ = carry;
            ++changes_;
        }
        energy_ = std::min(1.0, energy_ + dt * kEnergyRate);
    } else {
        energy_ = std::max(0.0, energy_ - dt * kEnergyRate);
    }
    return true;
}

// --- The fake spectrum ---------------------------------------------------------------------

void spectrumAt(const std::vector<Album>& library, TrackRef t, double position, std::span<float, kBands> out) {
    if (t.album >= library.size()) {
        std::ranges::fill(out, 0.f);
        return;
    }
    const std::uint64_t seed = mix(library[t.album].seed ^ (static_cast<std::uint64_t>(t.track) + 1) * 0x9E37ull);
    if (!(position > 0)) position = 0;
    const double bpm = 84 + 48 * hashUnit(seed, 1, 2);
    const double beat = position * bpm / 60.0;
    const double beatPhase = beat - std::floor(beat);
    const double pulse = std::exp(-beatPhase * 5.0);
    const double frames = position * 12.0;
    const double f0 = std::floor(frames);
    const double blend = frames - f0;
    const double smooth = blend * blend * (3 - 2 * blend);
    const auto k = static_cast<std::uint64_t>(f0);
    for (std::size_t i = 0; i < kBands; ++i) {
        const double n0 = hashUnit(seed, i, k), n1 = hashUnit(seed, i, k + 1);
        const double noise = n0 + (n1 - n0) * smooth;
        const double x = static_cast<double>(i) / static_cast<double>(kBands - 1);
        const double envelope = 0.92 - 0.5 * x;
        const double low = std::max(0.0, 1.0 - static_cast<double>(i) / 9.0);
        const double level = envelope * (0.3 + 0.7 * noise) * (0.8 + 0.2 * pulse) + 0.22 * pulse * low;
        out[i] = static_cast<float>(std::clamp(level, 0.0, 1.0));
    }
}

}  // namespace media_player
