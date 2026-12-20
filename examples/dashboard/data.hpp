// The dashboard's fake data: a seeded generator advanced in ticks of simulated time (the example
// ticks it every kFramesPerTick frames), so a run of n frames always gives the same numbers.
// Every name and value is invented.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace dashboard {

// Points in the traffic chart, in each KPI sparkline, the event table's longest length, and the
// ticks between two buckets of the traffic chart (a new bucket shifts in every 5 s at 60 fps).
inline constexpr std::size_t kHistory = 48, kSparkPoints = 24, kMaxEvents = 30, kTicksPerBucket = 20;
// Frames per data tick: 4 ticks a second at 60 frames a second.
inline constexpr std::uint64_t kFramesPerTick = 15;
inline constexpr std::size_t kKpis = 4, kChannels = 6, kSources = 4, kGoals = 3;
// The events the table opens with.
inline constexpr std::size_t kOpeningEvents = 18;

// A small deterministic generator (splitmix64): the same sequence on every compiler and standard
// library, which <random>'s distributions do not promise.
class Rng {
public:
    explicit Rng(std::uint64_t seed) : state_(seed) {}
    std::uint64_t next();
    // Uniform in [0, 1).
    double uniform();
    double range(double lo, double hi) { return lo + (hi - lo) * uniform(); }
    // Uniform in [0, n); 0 when n is 0.
    std::size_t below(std::size_t n);

private:
    std::uint64_t state_;
};

struct Kpi {
    std::string_view name, prefix;
    std::int64_t value = 0;
    // The previous period's value at the same point, which the delta compares against: it grows
    // by `previousRate` a tick, a little slower than the value itself on average.
    double previous = 1, previousRate = 0;
    std::vector<float> spark;  // kSparkPoints, oldest first
    double deltaPercent() const;
};

struct Goal {
    std::string_view name;
    double value = 0, target = 1;
    double fraction() const { return target > 0 ? value / target : 0; }
};

struct Event {
    std::uint64_t id = 0;        // grows with time: the newest event has the largest
    std::uint32_t seconds = 0;   // time of day
    std::size_t kind = 0, account = 0, region = 0;
    std::int64_t cents = 0;      // 0: no amount
};

// The date ranges of the header's Dropdown.
inline constexpr std::array<std::string_view, 4> kRanges{"Last 24 hours", "Last 7 days", "Last 30 days",
                                                         "Quarter to date"};

class Metrics {
public:
    explicit Metrics(std::uint64_t seed);

    // One step of simulated time.
    void tick();
    std::uint64_t ticks() const { return ticks_; }
    // The simulated time of day, in seconds.
    std::uint32_t clock() const { return clock_ % 86400; }

    // Switches the traffic chart's range (an index into kRanges), regenerating its history.
    void setRange(std::size_t range);
    std::size_t range() const { return range_; }

    const std::array<Kpi, kKpis>& kpis() const { return kpis_; }
    // The traffic chart: this period and the previous one, kHistory buckets each, oldest first.
    const std::vector<float>& current() const { return current_; }
    const std::vector<float>& previous() const { return previous_; }
    // The label under bucket i (axis) and in its tooltip (longer).
    std::string axisLabel(std::size_t i) const;
    std::string pointLabel(std::size_t i) const;

    static std::string_view channelName(std::size_t i);
    const std::array<float, kChannels>& channels() const { return channels_; }  // revenue, $k
    static std::string_view sourceName(std::size_t i);
    const std::array<float, kSources>& sources() const { return sources_; }  // visits
    const std::array<Goal, kGoals>& goals() const { return goals_; }

    // Newest first.
    const std::deque<Event>& events() const { return events_; }
    static std::string_view eventKind(std::size_t i);
    static std::string_view accountName(std::size_t i);
    static std::string_view regionName(std::size_t i);

    // Emitted through these counters rather than signals: the example compares them each frame.
    std::uint64_t eventsAdded() const { return eventsAdded_; }

private:
    float trafficAt(std::size_t bucket, bool previous);
    void regenerate();
    void addEvent();

    Rng rng_;
    std::uint64_t seed_;
    std::uint64_t ticks_ = 0, shifts_ = 0, nextEventId_ = 1, eventsAdded_ = 0;
    std::uint32_t clock_ = 14 * 3600 + 20 * 60;  // simulated time of day
    std::size_t range_ = 0;
    std::array<Kpi, kKpis> kpis_{};
    std::vector<float> current_, previous_;
    std::array<float, kChannels> channels_{};
    std::array<float, kSources> sources_{};
    std::array<Goal, kGoals> goals_{};
    std::deque<Event> events_;
};

// Number formats: 12480 -> "12,480"; 4812.0 -> "4.8k"; 124000 cents -> "$1,240.00".
std::string grouped(std::int64_t v);
std::string compact(double v);
std::string money(std::int64_t cents);
std::string clockText(std::uint32_t seconds);

}  // namespace dashboard
