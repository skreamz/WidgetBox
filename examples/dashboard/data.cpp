#include "data.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <utility>

namespace dashboard {

namespace {

constexpr std::array<std::string_view, kChannels> kChannelNames{"Organic", "Paid search", "Social",
                                                                "Email",   "Referral",    "Direct"};
constexpr std::array<std::string_view, kSources> kSourceNames{"Search", "Direct", "Social", "Referral"};
constexpr std::array<std::string_view, 6> kEventKinds{"Purchase", "Sign-up", "Upgrade",
                                                      "Trial started", "Refund", "Renewal"};
constexpr std::array<std::string_view, 16> kAccounts{
    "Blue Heron Studio", "Kestrel Labs",     "Maple & Finch",    "Orbit Bakery",
    "Quartz Freight",    "Saffron Clinic",   "Tidewater Co-op",  "Juniper Games",
    "Cobalt Dental",     "Larkspur Media",   "Ember Outfitters", "Fjordline Data",
    "Pebble & Pine",     "Halcyon Robotics", "Marigold Tea Co.", "Northgate Tools"};
constexpr std::array<std::string_view, 4> kRegions{"North America", "Europe", "Asia Pacific", "Latin America"};
constexpr std::array<std::string_view, 7> kWeekdays{"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
constexpr double kTau = 2 * std::numbers::pi;

// The traffic chart's buckets per range: minutes per bucket (24 h: 30 min; 7 d: 3.5 h; 30 d:
// 15 h; the quarter: 2 days) and the base level of visits per bucket.
constexpr std::array<std::uint32_t, 4> kBucketMinutes{30, 210, 900, 2880};
constexpr std::array<double, 4> kRangeLevel{3600, 21000, 82000, 240000};

}  // namespace

std::uint64_t Rng::next() {
    std::uint64_t z = (state_ += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

double Rng::uniform() { return static_cast<double>(next() >> 11) * 0x1.0p-53; }

std::size_t Rng::below(std::size_t n) { return n == 0 ? 0 : static_cast<std::size_t>(next() % n); }

double Kpi::deltaPercent() const {
    return previous > 0 ? (static_cast<double>(value) - previous) * 100.0 / previous : 0.0;
}

Metrics::Metrics(std::uint64_t seed) : rng_(seed), seed_(seed) {
    // The rates are about 90% of each value's average growth per tick (from the event mix in
    // addEvent and the walk in tick), so the deltas stay believable however long it runs.
    kpis_[0] = {.name = "Revenue", .prefix = "$", .value = 84210, .previous = 75130, .previousRate = 165, .spark = {}};
    kpis_[1] = {.name = "Active users", .prefix = "", .value = 12480, .previous = 11920, .previousRate = 1.8, .spark = {}};
    kpis_[2] = {.name = "Orders", .prefix = "", .value = 1342, .previous = 1215, .previousRate = 0.22, .spark = {}};
    kpis_[3] = {.name = "New sign-ups", .prefix = "", .value = 386, .previous = 412, .previousRate = 0.15, .spark = {}};
    for (Kpi& k : kpis_) {
        // A random walk ending near today's value.
        const double end = static_cast<double>(k.value);
        double v = end * rng_.range(0.78, 0.9);
        for (std::size_t i = 0; i < kSparkPoints; ++i) {
            v += (end - v) * 0.08 + end * rng_.range(-0.025, 0.03);
            k.spark.push_back(static_cast<float>(v));
        }
        k.spark.back() = static_cast<float>(end);
    }
    channels_ = {38.4f, 27.9f, 19.6f, 14.2f, 9.8f, 22.5f};
    for (float& c : channels_) c *= static_cast<float>(rng_.range(0.9, 1.1));
    sources_ = {21480, 12940, 8720, 5110};
    goals_[0] = {.name = "Quarterly revenue", .value = 864000, .target = 1200000};
    goals_[1] = {.name = "New customers", .value = 1240, .target = 2300};
    goals_[2] = {.name = "Support tickets closed", .value = 3720, .target = 4200};
    regenerate();
    // The opening events, oldest first, each a few seconds before the clock.
    clock_ -= static_cast<std::uint32_t>(kOpeningEvents * 40);
    for (std::size_t i = 0; i < kOpeningEvents; ++i) {
        clock_ += 40;
        addEvent();
    }
    eventsAdded_ = 0;
}

float Metrics::trafficAt(std::size_t bucket, bool previous) {
    // A daily wave (two humps a day for 24 h, a weekly wave for longer ranges), a slow trend
    // and noise.
    const double level = kRangeLevel[range_];
    const double t = static_cast<double>(bucket);
    const double cycles = range_ == 0 ? 1.0 : range_ == 1 ? 7.0 : range_ == 2 ? 4.3 : 13.0;
    const double phase = t / static_cast<double>(kHistory) * cycles * kTau;
    double v = level * (1.0 + 0.32 * std::sin(phase - 1.9) + 0.1 * std::sin(2 * phase + 0.4));
    v *= 1.0 + 0.0025 * t;  // growth
    if (previous) v *= 0.86;
    v *= rng_.range(0.94, 1.06);
    return static_cast<float>(std::max(0.0, v));
}

void Metrics::regenerate() {
    // Each range has its own stream, so switching back gives the same history.
    Rng saved = rng_;
    rng_ = Rng(seed_ * 31 + range_ * 7919 + 1);
    current_.clear();
    previous_.clear();
    for (std::size_t i = 0; i < kHistory; ++i) {
        current_.push_back(trafficAt(shifts_ + i, false));
        previous_.push_back(trafficAt(shifts_ + i, true));
    }
    rng_ = saved;
}

void Metrics::setRange(std::size_t range) {
    if (range >= kRanges.size() || range == range_) return;
    range_ = range;
    regenerate();
}

void Metrics::addEvent() {
    Event e;
    e.id = nextEventId_++;
    e.seconds = clock_ % 86400;
    // Purchases are the most common; refunds the rarest.
    const double r = rng_.uniform();
    e.kind = r < 0.42 ? 0 : r < 0.62 ? 1 : r < 0.74 ? 2 : r < 0.86 ? 3 : r < 0.93 ? 5 : 4;
    e.account = rng_.below(kAccounts.size());
    e.region = rng_.below(kRegions.size());
    switch (e.kind) {
    case 0: e.cents = static_cast<std::int64_t>(rng_.range(19, 640)) * 100 + static_cast<std::int64_t>(rng_.below(100)); break;
    case 2: e.cents = static_cast<std::int64_t>(rng_.range(120, 1800)) * 100; break;
    case 4: e.cents = -static_cast<std::int64_t>(rng_.range(19, 240)) * 100; break;
    case 5: e.cents = static_cast<std::int64_t>(rng_.range(240, 2400)) * 100; break;
    default: e.cents = 0; break;
    }
    events_.push_front(e);
    while (events_.size() > kMaxEvents) events_.pop_back();
    ++eventsAdded_;
    // The KPIs and the breakdowns follow the event.
    if (e.cents != 0) {
        kpis_[0].value += e.cents / 100;
        channels_[rng_.below(kChannels)] += static_cast<float>(static_cast<double>(e.cents) / 100000.0);
        goals_[0].value = std::min(goals_[0].target, goals_[0].value + static_cast<double>(e.cents) / 100.0);
    }
    if (e.kind == 0 || e.kind == 2) ++kpis_[2].value;
    if (e.kind == 1 || e.kind == 3) {
        ++kpis_[3].value;
        goals_[1].value = std::min(goals_[1].target, goals_[1].value + 1);
    }
}

void Metrics::tick() {
    ++ticks_;
    clock_ += 7;
    // Once a second (every 4th tick), active users wander, the newest traffic bucket fills up
    // and the sources count visits; between them only the events change things, so the window
    // has ticks with nothing to animate.
    if (ticks_ % 4 == 0) {
        kpis_[1].value += static_cast<std::int64_t>(rng_.range(-56, 72));
        current_.back() *= static_cast<float>(rng_.range(0.98, 1.048));
        for (float& s : sources_) s += static_cast<float>(rng_.range(0, 24));
    }
    if (rng_.uniform() < 0.3) goals_[2].value = std::min(goals_[2].target, goals_[2].value + 1);
    if (rng_.uniform() < 0.45) addEvent();
    // Each KPI's sparkline ends at its value; the previous period moves on too.
    for (Kpi& k : kpis_) {
        k.spark.back() = static_cast<float>(k.value);
        k.previous += k.previousRate;
    }
    if (ticks_ % kTicksPerBucket == 0) {
        ++shifts_;
        current_.erase(current_.begin());
        previous_.erase(previous_.begin());
        current_.push_back(trafficAt(shifts_ + kHistory - 1, false));
        previous_.push_back(trafficAt(shifts_ + kHistory - 1, true));
        for (Kpi& k : kpis_) {
            k.spark.erase(k.spark.begin());
            k.spark.push_back(static_cast<float>(k.value));
        }
    }
}

std::string Metrics::axisLabel(std::size_t i) const {
    const std::uint64_t minutes = (shifts_ + i) * kBucketMinutes[range_];
    char buf[32];
    switch (range_) {
    case 0: {
        // The window starts at 14:00 yesterday.
        const std::uint64_t m = (14 * 60 + minutes) % 1440;
        std::snprintf(buf, sizeof buf, "%02u:%02u", static_cast<unsigned>(m / 60), static_cast<unsigned>(m % 60));
        break;
    }
    case 1: {
        const std::uint64_t day = minutes / 1440;
        std::snprintf(buf, sizeof buf, "%s", kWeekdays[day % 7].data());
        break;
    }
    default: {
        // Days counted from Oct 1 (Oct 31 days, Nov 30, Dec 31).
        std::uint64_t day = minutes / 1440 + (range_ == 2 ? 49 : 0);
        static constexpr std::array<std::pair<std::string_view, unsigned>, 3> kMonths{
            {{"Oct", 31}, {"Nov", 30}, {"Dec", 31}}};
        std::size_t m = 0;
        while (m + 1 < kMonths.size() && day >= kMonths[m].second) day -= kMonths[m++].second;
        std::snprintf(buf, sizeof buf, "%s %u", kMonths[m].first.data(), static_cast<unsigned>(day + 1));
        break;
    }
    }
    return buf;
}

std::string Metrics::pointLabel(std::size_t i) const {
    if (range_ == 1) {
        const std::uint64_t minutes = (shifts_ + i) * kBucketMinutes[1];
        const std::uint64_t m = minutes % 1440;
        char buf[32];
        std::snprintf(buf, sizeof buf, "%s %02u:%02u", kWeekdays[(minutes / 1440) % 7].data(),
                      static_cast<unsigned>(m / 60), static_cast<unsigned>(m % 60));
        return buf;
    }
    return axisLabel(i);
}

std::string_view Metrics::channelName(std::size_t i) { return i < kChannelNames.size() ? kChannelNames[i] : ""; }
std::string_view Metrics::sourceName(std::size_t i) { return i < kSourceNames.size() ? kSourceNames[i] : ""; }
std::string_view Metrics::eventKind(std::size_t i) { return i < kEventKinds.size() ? kEventKinds[i] : ""; }
std::string_view Metrics::accountName(std::size_t i) { return i < kAccounts.size() ? kAccounts[i] : ""; }
std::string_view Metrics::regionName(std::size_t i) { return i < kRegions.size() ? kRegions[i] : ""; }

std::string grouped(std::int64_t v) {
    const bool negative = v < 0;
    // Through unsigned, so INT64_MIN does not overflow.
    std::uint64_t u = negative ? 0 - static_cast<std::uint64_t>(v) : static_cast<std::uint64_t>(v);
    std::string digits = std::to_string(u);
    std::string out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return negative ? "-" + out : out;
}

std::string compact(double v) {
    char buf[32];
    const double a = std::fabs(v);
    if (a >= 1e6)
        std::snprintf(buf, sizeof buf, "%.1fM", v / 1e6);
    else if (a >= 1e4)
        std::snprintf(buf, sizeof buf, "%.0fk", v / 1e3);
    else if (a >= 1e3)
        std::snprintf(buf, sizeof buf, "%.1fk", v / 1e3);
    else
        std::snprintf(buf, sizeof buf, "%.0f", v);
    return buf;
}

std::string money(std::int64_t cents) {
    const bool negative = cents < 0;
    const std::uint64_t u = negative ? 0 - static_cast<std::uint64_t>(cents) : static_cast<std::uint64_t>(cents);
    char frac[8];
    std::snprintf(frac, sizeof frac, ".%02u", static_cast<unsigned>(u % 100));
    return (negative ? "-$" : "$") + grouped(static_cast<std::int64_t>(u / 100)) + frac;
}

std::string clockText(std::uint32_t seconds) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02u:%02u:%02u", static_cast<unsigned>(seconds / 3600 % 24),
                  static_cast<unsigned>(seconds / 60 % 60), static_cast<unsigned>(seconds % 60));
    return buf;
}

}  // namespace dashboard
