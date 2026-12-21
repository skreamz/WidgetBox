#include "painter_shapes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <utility>
#include <vector>

#include "animation_detail.hpp"

namespace wb::detail {

namespace {

constexpr float kFringe = 0.5f;
// Points closer than this (pixels) are one point.
constexpr float kSamePoint = 1e-3f;
// The longest miter, over the offset it is for. The limiters below shorten those that don't fit.
constexpr float kMaxMiter = 64.f;
constexpr float kPi = std::numbers::pi_v<float>;

float dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
float length(Vec2 v) { return std::sqrt(dot(v, v)); }
bool finite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }
bool samePoint(Vec2 a, Vec2 b) { return dot(a - b, a - b) <= kSamePoint * kSamePoint; }

// Twice the signed area of a, b, c: positive when they turn clockwise on screen. In double, so
// it keeps its sign for long thin triangles.
double turn(Vec2 a, Vec2 b, Vec2 c) {
    const double ux = static_cast<double>(b.x) - static_cast<double>(a.x), uy = static_cast<double>(b.y) - static_cast<double>(a.y);
    const double vx = static_cast<double>(c.x) - static_cast<double>(a.x), vy = static_cast<double>(c.y) - static_cast<double>(a.y);
    return ux * vy - uy * vx;
}

double longestSide(Vec2 a, Vec2 b, Vec2 c) {
    return static_cast<double>(std::max({length(b - a), length(c - b), length(a - c)}));
}

// The triangle is turned over by more than a thousandth of a pixel.
bool flipped(Vec2 a, Vec2 b, Vec2 c) { return turn(a, b, c) < -1e-3 * longestSide(a, b, c); }

// The unit normal on the left of a -> b: outwards when the outline runs clockwise.
Vec2 leftNormal(Vec2 a, Vec2 b) {
    const Vec2 d = b - a;
    const float len = length(d);
    return len > 0.f ? Vec2{d.y / len, -d.x / len} : Vec2{};
}

// The vector that moves a corner so that both its edges (outward unit normals a and b) move by 1.
// On the side where the offset edges run into each other it has to be exact or they overlap.
Vec2 exactMiter(Vec2 a, Vec2 b) {
    const Vec2 m = (a + b) * 0.5f;
    const float l = length(m);
    return l > 1e-3f ? m * (std::min(1.f / l, kMaxMiter) / l) : Vec2{};
}

// The same for the side where they part, where a sharp corner would become a spike: at most 2
// long, shrinking for corners sharper than 60 degrees.
Vec2 boundedMiter(Vec2 a, Vec2 b) {
    const Vec2 m = (a + b) * 0.5f;
    const float l2 = dot(m, m);
    return l2 > 1e-6f ? m * std::min(1.f / l2, 4.f) : Vec2{};
}

// `shortEdge` is the length of the corner's shorter edge (pixels): an exact miter that would eat up
// more than that is cut down to it.
Vec2 fittedMiter(Vec2 a, Vec2 b, float shortEdge) {
    const Vec2 m = exactMiter(a, b);
    const float l = length(m), most = std::hypot(shortEdge / kFringe, 1.f);
    return l > most ? m * (most / l) : m;
}

void miters(Vec2 a, Vec2 b, bool convex, float shortEdge, Vec2& inward, Vec2& outward) {
    inward = convex ? fittedMiter(a, b, shortEdge) : boundedMiter(a, b);
    outward = convex ? boundedMiter(a, b) : fittedMiter(a, b, shortEdge);
}

// Halves a safe part; false when it was already 0.
bool shorten(float& by) {
    if (by == 0.f) return false;
    by = by > 1.f / 16.f ? by * 0.5f : 0.f;
    return true;
}

// The fringe quad between the solid edge s0-s1 and the clear edge c0-c1 of the outline's edge
// `along` (clockwise, the clear side on its left): shortens the miters that turn it over. True
// when something changed.
bool limitEdge(Vec2 along, Vec2 s0, Vec2 s1, Vec2 c0, Vec2 c1, float& in0, float& in1, float& out0, float& out1) {
    bool changed = false;
    const float slack = 1e-3f * length(along);
    const bool solidBack = dot(s1 - s0, along) < -slack, clearBack = dot(c1 - c0, along) < -slack;
    if (solidBack) {
        changed |= shorten(in0);
        changed |= shorten(in1);
    }
    if (clearBack) {
        changed |= shorten(out0);
        changed |= shorten(out1);
    }
    if (!solidBack && !clearBack && (flipped(s0, c1, s1) || flipped(s0, c0, c1))) {
        changed |= shorten(in0);
        changed |= shorten(in1);
        changed |= shorten(out0);
        changed |= shorten(out1);
    }
    return changed;
}

constexpr int kLimitPasses = 32;

struct Mesh {
    PainterScratch& s;
    float alpha = 1.f;  // of a shape thinner than a pixel

    void clear() {
        s.mesh.clear();
        s.meshIndices.clear();
    }
    std::uint32_t add(Vec2 pos, float coverage) {
        s.mesh.push_back({pos, coverage * alpha});
        return static_cast<std::uint32_t>(s.mesh.size() - 1);
    }
    void tri(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        if (a != b && b != c && a != c) s.meshIndices.insert(s.meshIndices.end(), {a, b, c});
    }
    void quad(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
        tri(a, b, c);
        tri(a, c, d);
    }
};

// ---- Polygons ----

// One full clockwise turn with no turn back. Rounding noise in the coordinates counts as straight.
bool convexOutline(const std::vector<Vec2>& p) {
    const std::size_t n = p.size();
    float extent = 0.f;
    for (Vec2 v : p) extent = std::max({extent, std::fabs(v.x), std::fabs(v.y)});
    const float noise = 2.f * std::numeric_limits<float>::epsilon() * extent;
    int turnsX = 0, turnsY = 0, firstX = 0, firstY = 0, lastX = 0, lastY = 0;
    const auto direction = [noise](float d, int& first, int& last, int& turns) {
        const int sign = d > noise ? 1 : d < -noise ? -1 : 0;
        if (sign == 0) return;
        if (first == 0) first = sign;
        else if (sign != last) ++turns;
        last = sign;
    };
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = p[i], b = p[(i + 1) % n], c = p[(i + 2) % n];
        if (turn(a, b, c) < -static_cast<double>(noise) * static_cast<double>(length(b - a) + length(c - b))) return false;
        direction(b.x - a.x, firstX, lastX, turnsX);
        direction(b.y - a.y, firstY, lastY, turnsY);
    }
    // More changes of direction is a star polygon or a spike there and back.
    return turnsX + (firstX != lastX ? 1 : 0) <= 2 && turnsY + (firstY != lastY ? 1 : 0) <= 2;
}

// Drops points that lie on the line through their neighbours, spikes of no width included.
void dropStraight(std::vector<Vec2>& p) {
    const auto straight = [](Vec2 a, Vec2 b, Vec2 c) {
        return std::fabs(turn(a, b, c)) <= 1e-4 * static_cast<double>(std::max(length(b - a), length(c - b)));
    };
    std::size_t m = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Vec2 v = p[i];
        while (m >= 2 && straight(p[m - 2], p[m - 1], v)) --m;
        if (m > 0 && samePoint(p[m - 1], v)) continue;
        p[m++] = v;
    }
    std::size_t from = 0;
    for (bool again = true; again && m - from >= 3;) {
        again = true;
        if (samePoint(p[m - 1], p[from]) || straight(p[m - 2], p[m - 1], p[from])) --m;
        else if (straight(p[m - 1], p[from], p[from + 1])) ++from;
        else again = false;
    }
    p.erase(p.begin() + static_cast<std::ptrdiff_t>(m), p.end());
    p.erase(p.begin(), p.begin() + static_cast<std::ptrdiff_t>(from));
}

constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

// The reflex corners of a ring in a grid of about one corner a cell: only they can lie inside an ear.
struct ReflexGrid {
    PainterScratch& s;
    const std::vector<Vec2>& p;
    Vec2 origin{};
    float across = 0, down = 0;  // cells per pixel
    int side = 1;                // cells each way

    static constexpr int kMaxSide = 64;

    int column(float x) const { return std::clamp(static_cast<int>((x - origin.x) * across), 0, side - 1); }
    int row(float y) const { return std::clamp(static_cast<int>((y - origin.y) * down), 0, side - 1); }
    std::size_t cell(Vec2 v) const {
        return static_cast<std::size_t>(row(v.y)) * static_cast<std::size_t>(side) + static_cast<std::size_t>(column(v.x));
    }

    // Takes the corners in s.reflex. A cell's corners are items[start[cell] .. start[cell] + held[cell]).
    void build() {
        Vec2 lo = p[0], hi = p[0];
        for (Vec2 v : p) {
            lo = {std::min(lo.x, v.x), std::min(lo.y, v.y)};
            hi = {std::max(hi.x, v.x), std::max(hi.y, v.y)};
        }
        origin = lo;
        side = std::clamp(static_cast<int>(std::sqrt(static_cast<float>(s.reflex.size()))), 1, kMaxSide);
        const auto perPixel = [this](float extent) { return extent > 0.f ? static_cast<float>(side) / extent : 0.f; };
        across = perPixel(hi.x - lo.x);
        down = perPixel(hi.y - lo.y);
        const std::size_t cells = static_cast<std::size_t>(side) * static_cast<std::size_t>(side);
        s.cellHeld.assign(cells, 0);
        s.cellStart.resize(cells);
        for (const std::uint32_t r : s.reflex) ++s.cellHeld[cell(p[r])];
        std::uint32_t at = 0;
        for (std::size_t c = 0; c < cells; ++c) {
            s.cellStart[c] = at;
            at += s.cellHeld[c];
            s.cellHeld[c] = 0;
        }
        s.cellItems.resize(s.reflex.size());
        s.cellPlace.assign(p.size(), kNone);
        for (const std::uint32_t r : s.reflex) {
            const std::size_t c = cell(p[r]);
            const std::uint32_t place = s.cellStart[c] + s.cellHeld[c]++;
            s.cellItems[place] = r;
            s.cellPlace[r] = place;
        }
    }
    bool holds(std::uint32_t v) const { return s.cellPlace[v] != kNone; }
    void remove(std::uint32_t v) {
        const std::size_t c = cell(p[v]);
        const std::uint32_t end = s.cellStart[c] + --s.cellHeld[c], place = s.cellPlace[v];
        s.cellItems[place] = s.cellItems[end];
        s.cellPlace[s.cellItems[place]] = place;
        s.cellPlace[v] = kNone;
    }

    // A corner in the triangle a, b, c (clockwise, its edges included) that is not one of its own.
    std::uint32_t inside(Vec2 a, Vec2 b, Vec2 c) const {
        const Vec2 corners[4] = {a, b, c, a};
        const int first = row(std::min({a.y, b.y, c.y})), last = row(std::max({a.y, b.y, c.y}));
        const float slack = across > 0.f ? 1e-3f / across : 0.f;
        for (int r = first; r <= last; ++r) {
            // The triangle's extent in this row of cells; the outer rows reach past the grid.
            float top = std::numeric_limits<float>::lowest(), bottom = std::numeric_limits<float>::max();
            if (r != first) top = origin.y + (static_cast<float>(r) - 1e-3f) / down;
            if (r != last) bottom = origin.y + (static_cast<float>(r) + 1.001f) / down;
            float x0 = std::numeric_limits<float>::max(), x1 = std::numeric_limits<float>::lowest();
            for (int e = 0; e < 3; ++e) {
                const Vec2 u = corners[e], v = corners[e + 1];
                if (std::max(u.y, v.y) < top || std::min(u.y, v.y) > bottom) continue;
                for (const Vec2 end : {u, v}) {
                    const float y = std::clamp(end.y, top, bottom);
                    const float x = y == end.y ? end.x : u.x + (v.x - u.x) * ((y - u.y) / (v.y - u.y));
                    x0 = std::min(x0, x);
                    x1 = std::max(x1, x);
                }
            }
            if (x0 > x1) continue;
            for (int k = column(x0 - slack), to = column(x1 + slack); k <= to; ++k) {
                const std::size_t at = static_cast<std::size_t>(r) * static_cast<std::size_t>(side) + static_cast<std::size_t>(k);
                s.steps += 1 + s.cellHeld[at];
                for (std::uint32_t i = 0; i < s.cellHeld[at]; ++i) {
                    const std::uint32_t item = s.cellItems[s.cellStart[at] + i];
                    const Vec2 v = p[item];
                    if (v == a || v == b || v == c) continue;
                    if (turn(a, b, v) >= 0 && turn(b, c, v) >= 0 && turn(c, a, v) >= 0) return item;
                }
            }
        }
        return kNone;
    }
};

// Two edges of the ring cross. Touching doesn't count.
bool crossesItself(const std::vector<Vec2>& p) {
    const std::size_t n = p.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = p[i], b = p[(i + 1) % n];
        const float x0 = std::min(a.x, b.x), x1 = std::max(a.x, b.x), y0 = std::min(a.y, b.y), y1 = std::max(a.y, b.y);
        for (std::size_t j = i + 2; j < n; ++j) {
            const Vec2 c = p[j], d = p[(j + 1) % n];
            if (std::max(c.x, d.x) < x0 || std::min(c.x, d.x) > x1 || std::max(c.y, d.y) < y0 || std::min(c.y, d.y) > y1) continue;
            if (turn(a, b, c) * turn(a, b, d) < 0 && turn(c, d, a) * turn(c, d, b) < 0) return true;
        }
    }
    return false;
}

// Ear-clips the clockwise ring `p` into s.triangles. Unforced, it gives up (false) as soon as the
// ring has no ear, which means it crosses itself; the triangles of a finished run all have the
// ring's own orientation, so none of them overlap. Forced, it always finishes, for a ring that
// crossed itself to begin with, and leaves out the triangles that are turned over.
//
// A corner is tested when its neighbours change, or when the reflex corner that blocked it goes, so
// simple rings usually cost little more than their points; coils of long thin triangles cost the most.
// At a quarter of the square of the points a ring that crosses itself counts as without an ear from
// there on. One that doesn't cross itself always has an ear, and is finished whatever it takes.
bool clipEars(PainterScratch& s, const std::vector<Vec2>& p, bool force) {
    const auto n = static_cast<std::uint32_t>(p.size());
    std::size_t limit = s.steps + (s.stepLimit > 0 ? s.stepLimit : static_cast<std::size_t>(n) * n / 4 + 64u * static_cast<std::size_t>(n));
    auto& prev = s.ringPrev;
    auto& next = s.ringNext;
    s.triangles.clear();
    prev.resize(n);
    next.resize(n);
    s.reflex.clear();
    for (std::uint32_t i = 0; i < n; ++i) {
        prev[i] = (i + n - 1) % n;
        next[i] = (i + 1) % n;
        if (turn(p[prev[i]], p[i], p[next[i]]) <= 0) s.reflex.push_back(i);
    }
    ReflexGrid grid{s, p};
    grid.build();
    // The corners to test, first in first out: that spreads the triangles over the shape. Each is in
    // the queue once at most (queued), so a ring buffer of n holds them.
    auto& queue = s.earQueue;
    auto& queued = s.earQueued;
    queue.resize(n);
    queued.assign(n, 1);
    for (std::uint32_t i = 0; i < n; ++i) queue[i] = i;
    std::uint32_t head = 0, waiting = n;
    const auto enqueue = [&](std::uint32_t v) {
        if (queued[v] != 0) return;
        queued[v] = 1;
        queue[(head + waiting++) % n] = v;
    };
    // The corners each reflex corner blocks, as doubly linked lists.
    auto& blocked = s.earBlocked;  // the first one it blocks
    auto& after = s.earAfter;
    auto& before = s.earBefore;    // the one before in the list; for the first, n + its blocker
    blocked.assign(n, kNone);
    after.assign(n, kNone);
    before.assign(n, kNone);
    const auto unblock = [&](std::uint32_t v) {
        if (before[v] == kNone) return;
        if (before[v] >= n) blocked[before[v] - n] = after[v];
        else after[before[v]] = after[v];
        if (after[v] != kNone) before[after[v]] = before[v];
        before[v] = after[v] = kNone;
    };
    const auto shedReflex = [&](std::uint32_t r) {
        if (!grid.holds(r)) return;
        grid.remove(r);
        while (blocked[r] != kNone) {
            const std::uint32_t v = blocked[r];
            ++s.steps;
            unblock(v);
            enqueue(v);
        }
    };
    std::uint32_t left = n, at = 0, live = 0;  // live: a corner that is left
    bool givenUp = false;                     // on testing
    while (left > 3) {
        bool ear = false;
        while (!ear && waiting > 0 && !givenUp) {
            if (s.steps >= limit) {
                givenUp = crossesItself(p);
                limit = std::numeric_limits<std::size_t>::max();
                continue;
            }
            at = queue[head];
            head = (head + 1) % n;
            --waiting;
            queued[at] = 0;
            ++s.steps;
            if (next[at] == at) continue;  // already taken off
            const Vec2 a = p[prev[at]], b = p[at], c = p[next[at]];
            const double t = turn(a, b, c);
            if (std::fabs(t) <= 1e-5 * longestSide(a, b, c)) {
                ear = true;  // straight: taking it off changes nothing
            } else if (t > 0) {
                const std::uint32_t by = grid.inside(a, b, c);
                if (by == kNone) {
                    ear = true;
                } else {
                    after[at] = blocked[by];
                    before[at] = n + by;
                    if (after[at] != kNone) before[after[at]] = at;
                    blocked[by] = at;
                }
            }
        }
        if (!ear) {
            if (!force) return false;
            at = live;
        }
        const std::uint32_t a = prev[at], c = next[at];
        if (ear || turn(p[a], p[at], p[c]) > 0) s.triangles.insert(s.triangles.end(), {a, at, c});
        next[a] = c;
        prev[c] = a;
        next[at] = at;
        --left;
        unblock(at);
        shedReflex(at);
        for (const std::uint32_t v : {a, c}) {
            if (grid.holds(v) && turn(p[prev[v]], p[v], p[next[v]]) > 0) shedReflex(v);
            unblock(v);
            enqueue(v);
        }
        live = next[c];  // any would do; moving on spreads the triangles of a forced run
    }
    at = live;
    const std::uint32_t a = prev[at], c = next[at];
    const bool over = flipped(p[a], p[at], p[c]);
    if (over && !force) return false;
    if (!over) s.triangles.insert(s.triangles.end(), {a, at, c});
    return true;
}

// Moves a concave outline by its miters into s.solid and s.clear, shortened where the fringe (and
// with `withTriangles` the interior's triangles) would turn over: parts thinner than a pixel.
void moveOutline(PainterScratch& s, const std::vector<Vec2>& p, bool withTriangles) {
    const std::size_t n = p.size();
    // Only an outline that crosses itself has miters that leave its box (by more than the fringe).
    Vec2 lo = p[0], hi = p[0];
    for (Vec2 v : p) {
        lo = {std::min(lo.x, v.x), std::min(lo.y, v.y)};
        hi = {std::max(hi.x, v.x), std::max(hi.y, v.y)};
    }
    const auto boxed = [&](Vec2 v, float by) {
        return Vec2{std::clamp(v.x, lo.x - by, hi.x + by), std::clamp(v.y, lo.y - by, hi.y + by)};
    };
    const auto place = [&] {
        s.solid.resize(n);
        s.clear.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            s.solid[i] = boxed(p[i] - s.inward[i] * (kFringe * s.inwardBy[i]), 0.f);
            s.clear[i] = boxed(p[i] + s.outward[i] * (kFringe * s.outwardBy[i]), 2.f * kFringe);
        }
    };
    for (int pass = 0; pass < kLimitPasses; ++pass) {
        place();
        bool changed = false;
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t j = (i + 1) % n;
            changed |= limitEdge(p[j] - p[i], s.solid[i], s.solid[j], s.clear[i], s.clear[j], s.inwardBy[i],
                                 s.inwardBy[j], s.outwardBy[i], s.outwardBy[j]);
        }
        if (withTriangles) {
            for (std::size_t k = 0; k + 2 < s.triangles.size(); k += 3) {
                const std::uint32_t a = s.triangles[k], b = s.triangles[k + 1], c = s.triangles[k + 2];
                if (!flipped(s.solid[a], s.solid[b], s.solid[c])) continue;
                changed |= shorten(s.inwardBy[a]);
                changed |= shorten(s.inwardBy[b]);
                changed |= shorten(s.inwardBy[c]);
            }
        }
        if (!changed) return;
    }
    // Still moving after that many passes: the outline itself is always sound.
    std::ranges::fill(s.inwardBy, 0.f);
    place();
}

// Where the lines through p with unit normal a and through q with unit normal b meet after moving
// by `by` along their normals.
Vec2 offsetCrossing(Vec2 p, Vec2 a, Vec2 q, Vec2 b, float by) {
    const double ax = static_cast<double>(a.x), ay = static_cast<double>(a.y);
    const double bx = static_cast<double>(b.x), by2 = static_cast<double>(b.y);
    const double rb = static_cast<double>(by), ra = static_cast<double>(dot(a, p - q)) + rb;
    const double det = ax * by2 - ay * bx;
    return q + Vec2{static_cast<float>((ra * by2 - rb * ay) / det), static_cast<float>((ax * rb - bx * ra) / det)};
}

// Insets the convex clockwise outline `p` by `by` pixels into s.solid, one point for each of p's.
// Edges the inset swallows leave their points together where the edges around them meet. False
// when nothing would be left.
bool insetConvex(PainterScratch& s, const std::vector<Vec2>& p, float by) {
    const auto n = static_cast<std::uint32_t>(p.size());
    auto& prev = s.ringPrev;  // the edges left; edge i runs from point i, and a swallowed one has prev == self
    auto& next = s.ringNext;
    auto& normal = s.edges;
    prev.resize(n);
    next.resize(n);
    normal.resize(n);
    s.solid.resize(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        prev[i] = (i + n - 1) % n;
        next[i] = (i + 1) % n;
        normal[i] = leftNormal(p[i], p[next[i]]);
    }
    for (std::uint32_t i = 0; i < n; ++i) {
        // Exactly on both offset edges, however sharp the corner: one cut short would tilt them.
        const Vec2 a = normal[prev[i]], b = normal[i];
        if (dot(a, b) > 0.f) s.solid[i] = p[i] - exactMiter(a, b) * by;
        else if (a.x * b.y - a.y * b.x > 1e-6f) s.solid[i] = offsetCrossing(p[i], a, p[i], b, -by);
        else return false;
    }
    std::uint32_t left = n, e = 0, checked = 0;  // `checked` edges up to e still run forwards
    while (checked < left) {
        const std::uint32_t b = next[e];
        const Vec2 along{-normal[e].y, normal[e].x};
        if (dot(s.solid[b] - s.solid[e], along) >= -1e-4f) {
            ++checked;
            e = b;
            continue;
        }
        const std::uint32_t a = prev[e];
        if (--left < 3) return false;
        const Vec2 na = normal[a], nb = normal[b];
        if (na.x * nb.y - na.y * nb.x > 1e-6f) {
            s.solid[b] = offsetCrossing(p[a], na, p[b], nb, -by);
        } else if (dot(na, nb) > 0.f) {
            s.solid[b] = (s.solid[e] + s.solid[b]) * 0.5f;
        } else {
            return false;  // the edges around it face each other: they have crossed
        }
        next[a] = b;
        prev[b] = a;
        prev[e] = e;
        // The edges on both sides of it changed: the last one checked, and the first when b is it.
        checked = checked > 2 ? checked - 2 : 0;
        e = a;
    }
    for (std::uint32_t k = 2 * n; k-- > 0;)
        if (prev[k % n] == k % n) s.solid[k % n] = s.solid[(k + 1) % n];
    return true;
}

// ---- Areas ----

// One side of a chart area: the points [first, last] of `p`, all above the baseline (side 1) or
// all below it (side -1), where only the ends may lie on it.
struct Lobe {
    std::size_t first = 0, last = 0;
    float side = 1;
    bool joinFirst = false, joinLast = false;  // that end carries on in a fine stretch (addFineStretch)
};

// The heights over the baseline, both at least 0, of the solid line and of the solid baseline in a
// column where the line is `line` high and its solid point `solid`. Where they would cross (an area
// thinner than a pixel) both are halfway.
struct Levels {
    float line = 0, base = 0;
};

Levels solidLevels(float solid, float line) {
    if (solid >= kFringe) return {solid, kFringe};
    const float middle = std::clamp((solid + kFringe) * 0.5f, 0.f, line);
    return {middle, middle};
}

int sideOf(const std::vector<Vec2>& p, std::size_t seg, float base) {
    const float h = (base - p[seg].y) + (base - p[seg + 1].y);
    return h > 0.f ? 1 : h < 0.f ? -1 : 0;
}

// Where a lobe ends on the baseline: the way out on its line and on its baseline side, and, when
// another lobe starts there, the coverage at the point both share.
struct Tip {
    Vec2 line{}, base{};
    float joint = -1;  // < 0: the tip stands alone
};

Tip lobeTip(const std::vector<Vec2>& p, std::size_t at, const Lobe& l, float base) {
    const bool start = at == l.first;
    const std::size_t own = start ? at : at - 1;
    const Vec2 lineOut = leftNormal(p[own], p[own + 1]) * l.side, baseOut{0.f, l.side};
    const bool hasOther = start ? at > 0 : at + 1 < p.size();
    const std::size_t other = start ? at - 1 : at;
    const int otherSide = hasOther ? sideOf(p, other, base) : 0;
    if (otherSide == 0) {
        const Vec2 m = boundedMiter(lineOut, baseOut);
        return {m, m, -1.f};
    }
    // The fringes of both lobes meet halfway through the gaps above and below the point.
    const auto upper = [&](std::size_t seg, bool above) { return above ? leftNormal(p[seg], p[seg + 1]) : Vec2{0.f, -1.f}; };
    const auto lower = [&](std::size_t seg, bool above) {
        return above ? Vec2{0.f, 1.f} : leftNormal(p[seg], p[seg + 1]) * -1.f;
    };
    const auto angle = [&](std::size_t seg) {
        const Vec2 d = p[seg + 1] - p[seg];
        return std::atan2(std::fabs(d.y), std::fabs(d.x));
    };
    const bool above = l.side > 0.f;
    // Sideways, only halfway to where the line next meets the baseline, whose fringes begin there.
    std::size_t before = at - 1, after = at + 1;
    while (before > 0 && p[before].y != base) --before;
    while (after + 1 < p.size() && p[after].y != base) ++after;
    const float mostLeft = p[at].x - p[before].x, mostRight = p[after].x - p[at].x;  // twice the half: per kFringe
    const auto fit = [&](Vec2 m) { return Vec2{std::clamp(m.x, -mostLeft, mostRight), m.y}; };
    const Vec2 up = fit(exactMiter(upper(own, above), upper(other, otherSide > 0)));
    const Vec2 down = fit(exactMiter(lower(own, above), lower(other, otherSide > 0)));
    return {above ? up : down, above ? down : up, (angle(own) + angle(other)) / (2.f * kPi)};
}

// Puts the x of v[first..last) in order: a run that goes back (the offset sides of a part narrower
// than a pixel, or of a gap that narrow, have crossed) moves to the middle of its extent. Such a run
// also ends where its extreme point does, `down` its lowest on screen or else its highest, so that
// it goes to that end and back once. `pt` holds the line's own points.
void orderX(PainterScratch& s, const Vec2* pt, std::vector<Vec2>& v, std::size_t first, std::size_t last, bool down) {
    auto& runs = s.runs;
    runs.clear();
    for (std::size_t i = first; i < last; ++i) {
        PainterScratch::Run r{v[i].x, v[i].x, 1};
        while (!runs.empty() && runs.back().lo + runs.back().hi > r.lo + r.hi + 2.f * kSamePoint) {
            r = {std::min(r.lo, runs.back().lo), std::max(r.hi, runs.back().hi), r.count + runs.back().count};
            runs.pop_back();
        }
        runs.push_back(r);
    }
    std::size_t i = first;
    float x = std::numeric_limits<float>::lowest();
    for (const PainterScratch::Run& r : runs) {
        x = std::max(x, (r.lo + r.hi) * 0.5f);
        std::size_t extreme = i;
        for (std::size_t k = i + 1; k < i + r.count; ++k)
            if (down ? pt[k].y > pt[extreme].y : pt[k].y < pt[extreme].y) extreme = k;
        const float stop = v[extreme].y;
        for (std::uint32_t k = 0; k < r.count; ++k, ++i) v[i] = {x, down ? std::min(v[i].y, stop) : std::max(v[i].y, stop)};
    }
}

// The stretches of `line` (left to right) finer than a pixel, as pairs of the first and last point of
// each. Drawing those edge by edge would pile their fringes up. A stretch is made of teeth: a slope up
// and the next one down, or the other way round, with what is flat between them. A tooth is narrow
// when its slopes are less than a pixel apart, measured halfway up.
//
// The bars and gaps of a step chart have vertical sides, which draw exactly edge by edge, fringes and
// all, down to about half a pixel. So those only count below that, and only in a row: a lone thin bar
// or gap stays as it is, and so do the wide bars beside it.
void findFineStretches(PainterScratch& s, const std::vector<Vec2>& line, std::vector<std::uint32_t>& out) {
    out.clear();
    auto& slopes = s.ringPrev;  // the first and last point of each slope, up and down in turn
    slopes.clear();
    float going = 0.f;
    for (std::size_t i = 0; i + 1 < line.size(); ++i) {
        const float d = line[i + 1].y - line[i].y;
        if (d == 0.f) continue;
        if (d * going > 0.f) slopes.back() = static_cast<std::uint32_t>(i + 1);
        else slopes.insert(slopes.end(), {static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(i + 1)});
        going = d;
    }
    const std::size_t teeth = slopes.size() < 4 ? 0 : slopes.size() / 2 - 1;
    const auto x = [&](std::size_t end) { return line[slopes[end]].x; };
    const auto upright = [&](std::size_t k) { return std::max(x(2 * k + 1) - x(2 * k), x(2 * k + 3) - x(2 * k + 2)) < 0.1f; };
    const auto narrow = [&](std::size_t k) {
        const float width = ((x(2 * k + 2) - x(2 * k)) + (x(2 * k + 3) - x(2 * k + 1))) * 0.5f;
        return width < (upright(k) ? 0.5f : 0.999f);  // short of 1, so that rounding doesn't tip points a pixel apart
    };
    for (std::size_t k = 0; k < teeth; ++k) {
        if (!narrow(k)) continue;
        if (upright(k) && !(k > 0 && narrow(k - 1)) && !(k + 1 < teeth && narrow(k + 1))) continue;
        const std::uint32_t first = slopes[2 * k], last = slopes[2 * k + 3];
        if (!out.empty() && first <= out.back()) out.back() = last;
        else out.insert(out.end(), {first, last});
    }
}

// Draws the fine stretch [first, last] of `line` as one strip with a point for each pixel column it
// crosses: from solid at the lowest height in the column (or higher, where that gives the line's
// mean) to clear at the highest, so a spike shows and the column's area is about right. On both sides
// of the baseline at once, so nothing overlaps there. Its ends match the columns of joined lobes; an
// end of the whole line gets the area's vertical side instead.
void addFineStretch(PainterScratch& s, const std::vector<Vec2>& line, std::size_t first, std::size_t last, float base) {
    Mesh m{s};
    struct Column {
        std::uint32_t clearTop, top, bottom, clearBottom;
    } before{};
    bool started = false;
    // Heights over the baseline: where the colour ends and starts being solid, at the top and the bottom.
    const auto add = [&](float x, float clearTop, float top, float bottom, float clearBottom, float coverage) {
        const Column c{m.add({x, base - clearTop}, 0.f), m.add({x, base - top}, coverage), m.add({x, base - bottom}, coverage),
                       m.add({x, base - clearBottom}, 0.f)};
        if (started) {
            m.quad(before.clearTop, c.clearTop, c.top, before.top);
            m.quad(before.top, c.top, c.bottom, before.bottom);
            m.quad(before.clearBottom, c.clearBottom, c.bottom, before.bottom);  // split as the top's mirror image
        }
        before = c;
        started = true;
        return c;
    };
    const auto addEnd = [&](std::size_t at, float x) {
        const float h = base - line[at].y, line0 = std::fabs(h);
        const Levels l = solidLevels(line0 - kFringe, line0);
        return h >= 0.f ? add(x, line0 + kFringe, l.line, l.base, -kFringe, 1.f) : add(x, kFringe, -l.base, -l.line, -line0 - kFringe, 1.f);
    };
    const auto addSide = [&](const Column& c, float x, float h) {
        const std::uint32_t top = m.add({x, base - std::max(h, 0.f) - kFringe}, 0.f);
        const std::uint32_t bottom = m.add({x, base - std::min(h, 0.f) + kFringe}, 0.f);
        m.quad(c.top, c.bottom, bottom, top);
        m.tri(c.top, top, c.clearTop);
        m.tri(c.bottom, c.clearBottom, bottom);
    };
    const float x0 = line[first].x, x1 = line[last].x;
    const float indent = std::min(kFringe, (x1 - x0) * 0.25f);  // of a side, never past a column's middle
    const Column start = addEnd(first, first == 0 ? x0 + indent : x0);
    if (first == 0) addSide(start, x0 - kFringe, base - line[first].y);
    std::size_t k = first;
    for (float lo = x0; lo < x1;) {
        // Whole pixel columns; one of under half a pixel at an end joins its neighbour.
        float hi = std::floor(lo + 0.5f) + 1.f;
        if (!(hi > lo) || x1 - hi < 0.5f) hi = x1;
        const auto heightAt = [&](std::size_t seg, float x) {
            const Vec2 a = line[seg], b = line[seg + 1];
            const float along = b.x > a.x ? std::clamp((x - a.x) / (b.x - a.x), 0.f, 1.f) : 1.f;
            return base - (a.y + (b.y - a.y) * along);
        };
        float highest = std::numeric_limits<float>::lowest(), lowest = std::numeric_limits<float>::max();
        double above = 0, below = 0;  // the areas on both sides
        for (;; ++k) {
            const float from = std::max(lo, line[k].x), to = std::min(hi, line[k + 1].x);
            const float ha = line[k].x >= lo ? base - line[k].y : heightAt(k, from);
            const float hb = line[k + 1].x <= hi ? base - line[k + 1].y : heightAt(k, to);
            highest = std::max({highest, ha, hb});
            lowest = std::min({lowest, ha, hb});
            const float up = std::max(ha, 0.f) + std::max(hb, 0.f), down = std::max(-ha, 0.f) + std::max(-hb, 0.f);
            // Of an edge that crosses the baseline, each side has its own share of the width.
            const float share = up > 0.f && down > 0.f ? up / (up + down) : 1.f;
            const double half = static_cast<double>(std::max(to - from, 0.f)) * 0.5;
            above += half * static_cast<double>(up * share);
            below += half * static_cast<double>(down * (up > 0.f && down > 0.f ? 1.f - share : 1.f));
            if (line[k + 1].x > hi || k + 1 >= last) break;
        }
        // One side: the solid height that gives the mean over a fade to `peak`, not below `least`; where
        // even a fade from the baseline is too much, that starts fainter.
        struct Fade {
            float solid = 0, coverage = 1;
        };
        const auto fade = [&](double area, float peak, float least) -> Fade {
            if (!(peak > 0.f)) return {};
            const float solid = 2.f * static_cast<float>(area / static_cast<double>(hi - lo)) - peak;
            if (solid >= 0.f || least > 0.f) return {std::clamp(solid, std::max(least, 0.f), peak), 1.f};
            return {0.f, std::max((solid + peak) / peak, 0.5f)};
        };
        const float up = std::max(highest, 0.f), down = std::max(-lowest, 0.f);
        const Fade over = fade(above, up, lowest), under = fade(below, down, -highest);
        float top = over.solid - kFringe, bottom = kFringe - under.solid;
        if (top < bottom) top = bottom = std::clamp((top + bottom) * 0.5f, -under.solid, over.solid);
        const float coverage = up > 0.f && down > 0.f && over.solid + under.solid <= 0.f ? (over.coverage + under.coverage) * 0.5f
                                                                                       : std::min(over.coverage, under.coverage);
        add((lo + hi) * 0.5f, up + kFringe, top, bottom, -down - kFringe, coverage);
        lo = hi;
    }
    const bool closes = last + 1 == line.size();
    const Column end = addEnd(last, closes ? x1 - indent : x1);
    if (closes) addSide(end, x1 + kFringe, base - line[last].y);
}

// The points [first, last] of `line` into `out`, with a point wherever they cross the baseline.
void addCrossings(const std::vector<Vec2>& line, std::size_t first, std::size_t last, float base, std::vector<Vec2>& out) {
    out.clear();
    for (std::size_t i = first; i <= last; ++i) {
        const Vec2 q = line[i];
        if (!out.empty()) {
            const Vec2 a = out.back();
            const float ha = a.y - base, hb = q.y - base;
            if ((ha < 0.f && hb > 0.f) || (ha > 0.f && hb < 0.f))
                out.push_back({std::clamp(a.x + (q.x - a.x) * (ha / (ha - hb)), a.x, q.x), base});
        }
        out.push_back(q);
    }
}

// Moves the corners `out` of an area's line, already offset by their miters, past the edges that the
// offset swallows: the corners of such an edge meet where the edges around it do. normal[k] is the
// outward normal of the edge that ends at pt[k], normal[0] and normal[n] those of the area's own
// sides. Solid corners are inside the line, clear ones outside it. A corner made this way goes no
// higher (solid) or lower (clear) than the points it stands for. `keepFirst` and `keepLast` leave
// the end corners where they are.
void swallowEdges(PainterScratch& s, const Vec2* pt, std::size_t n, const std::vector<Vec2>& normal, float base,
                  float side, bool solid, bool keepFirst, bool keepLast, std::vector<Vec2>& out) {
    auto& prev = s.ringPrev;
    auto& next = s.ringNext;
    const auto last = static_cast<std::uint32_t>(n);
    prev.resize(n + 1);
    next.resize(n + 1);
    for (std::uint32_t k = 0; k <= last; ++k) {
        prev[k] = k - 1;
        next[k] = k + 1;
    }
    // The highest (or lowest) of the points a corner stands for, kept at its first and last index.
    auto& extreme = s.inwardBy;
    extreme.resize(n);
    for (std::size_t i = 0; i < n; ++i) extreme[i] = (base - pt[i].y) * side;
    for (std::uint32_t k = 1; k != last;) {
        const Vec2 along = Vec2{-normal[k].y, normal[k].x} * side;
        if (dot(out[k] - out[k - 1], along) >= -1e-4f) {
            k = next[k];
            continue;
        }
        const std::uint32_t a = prev[k], b = next[k];
        const Vec2 na = normal[a], nb = normal[b];
        const float cross = (na.x * nb.y - na.y * nb.x) * side;
        const bool first = a == 0 && keepFirst, final = b == last && keepLast;
        if (first && final) {  // both ends stay: so does the edge between them
            k = b;
            continue;
        }
        const float limit = solid ? std::max(extreme[k - 1], extreme[k]) : std::min(extreme[k - 1], extreme[k]);
        Vec2 at = (out[k] + out[k - 1]) * 0.5f;
        if (first || final) {
            at = out[first ? 0 : n - 1];
        } else if (a == 0 && b == last) {
            at = {(pt[0].x + pt[n - 1].x) * 0.5f, base};  // nothing is left
        } else if (solid ? cross > 0.02f : cross < -0.02f) {
            const Vec2 meet = offsetCrossing(pt[a == 0 ? 0 : a - 1], na, pt[b - 1], nb, solid ? -kFringe : kFringe);
            if (length(meet - at) < kMaxMiter) at = meet;
        }
        if (!first && !final) {
            // A clear corner lies in a dip, so no higher than the fringe of the edges around it.
            const auto heightOf = [&](std::size_t i) { return (base - pt[i].y) * side; };
            const float around = std::max(heightOf(a == 0 ? 0 : a - 1), heightOf(std::min<std::size_t>(b, n - 1)));
            const float ceiling = solid ? limit : around + kFringe;
            // The ceiling wins: it can be below the least height of a clear corner.
            const float wanted = (base - at.y) * side;
            const float height = std::min(solid ? wanted : std::max(wanted, limit), ceiling);
            at.y = base - height * side;
        }
        out[b - 1] = out[a] = at;
        extreme[b - 1] = extreme[a] = limit;
        next[a] = b;
        prev[b] = a;
        k = a > 0 ? a : b;
    }
    for (std::uint32_t a = 0; a != last; a = next[a])
        for (std::uint32_t c = a; c + 1 < next[a]; ++c) out[c] = out[next[a] - 1];
}

// The interior is cut into columns, each from the line straight down to the baseline, so it is
// sound as long as the solid points are in order and on their side of the solid baseline.
void addLobe(PainterScratch& s, const std::vector<Vec2>& p, const Lobe& l, float base) {
    const std::size_t n = l.last - l.first + 1;
    const Vec2* const pt = p.data() + l.first;
    const bool tip0 = pt[0].y == base && !l.joinFirst, tip1 = pt[n - 1].y == base && !l.joinLast;
    const auto lineOut = [&](std::size_t seg) { return leftNormal(pt[seg], pt[seg + 1]) * l.side; };
    const Vec2 baseOut{0.f, l.side};
    s.solid.resize(n);
    s.clear.resize(n);
    const auto place = [&](std::size_t i, Vec2 inward, Vec2 outward) {
        s.solid[i] = pt[i] - inward * kFringe;
        s.clear[i] = pt[i] + outward * kFringe;
    };
    Vec2 in{}, out{};
    for (std::size_t i = 1; i + 1 < n; ++i) {
        const bool convex = turn(pt[i - 1], pt[i], pt[i + 1]) * static_cast<double>(l.side) > 0;
        miters(lineOut(i - 1), lineOut(i), convex, kMaxMiter, in, out);
        place(i, in, out);
    }
    Tip ends[2];
    for (int e = 0; e < 2; ++e) {
        const std::size_t i = e == 0 ? 0 : n - 1, seg = e == 0 ? 0 : n - 2;
        const Vec2 line = lineOut(seg);
        if (e == 0 ? l.joinFirst : l.joinLast) {  // straight up and down, as addFineStretch's columns
            place(i, baseOut * -1.f, baseOut * -1.f);
            ends[e].base = baseOut;
        } else if (e == 0 ? tip0 : tip1) {
            ends[e] = lobeTip(p, l.first + i, l, base);
            place(i, exactMiter(line, baseOut), ends[e].line);
        } else {  // the vertical side of the area
            const Vec2 wall{e == 0 ? -1.f : 1.f, 0.f};
            miters(wall, line, true, kMaxMiter, in, out);
            place(i, in, out);
            ends[e].base = wall + baseOut;
        }
    }
    auto& normal = s.edges;
    normal.resize(n + 1);
    for (std::size_t k = 1; k < n; ++k) normal[k] = lineOut(k - 1);
    normal[0] = tip0 ? baseOut : Vec2{-1.f, 0.f};
    normal[n] = tip1 ? baseOut : Vec2{1.f, 0.f};
    swallowEdges(s, pt, n, normal, base, l.side, true, l.joinFirst, l.joinLast, s.solid);
    swallowEdges(s, pt, n, normal, base, l.side, false, true, true, s.clear);
    const std::size_t from = l.joinFirst ? 1 : 0, to = l.joinLast ? n - 1 : n;
    for (std::size_t i = from; i < to; ++i) s.solid[i].x = std::clamp(s.solid[i].x, pt[0].x, pt[n - 1].x);
    if (from < to) orderX(s, pt, s.solid, from, to, l.side < 0.f);  // to the peaks
    // The ends of the clear lines stay where they are: another lobe may share them.
    const float left = std::min(s.clear[0].x, s.clear[n - 1].x), right = std::max(s.clear[0].x, s.clear[n - 1].x);
    for (std::size_t i = 1; i + 1 < n; ++i) s.clear[i].x = std::clamp(s.clear[i].x, left, right);
    const float baseLeft = pt[0].x + (tip0 && ends[0].joint < 0.f ? ends[0].line : ends[0].base).x * kFringe;
    const float baseRight = std::max(baseLeft, pt[n - 1].x + (tip1 && ends[1].joint < 0.f ? ends[1].line : ends[1].base).x * kFringe);
    if (n > 2) orderX(s, pt, s.clear, 1, n - 1, l.side > 0.f);  // to the dips
    // The heights of the solid line and of the solid baseline over the baseline.
    auto &height = s.inwardBy, &inset = s.outwardBy;
    height.resize(n);
    inset.resize(n);
    const auto settle = [&](std::size_t i) {
        const float h = (base - s.solid[i].y) * l.side;
        const bool tip = (i == 0 && tip0) || (i == n - 1 && tip1);
        const Levels levels = tip ? Levels{std::max(h, 0.f), kFringe} : solidLevels(h, std::fabs(pt[i].y - base));
        height[i] = levels.line;
        inset[i] = levels.base;
        s.solid[i].y = base - l.side * height[i];
    };
    for (std::size_t i = 0; i < n; ++i) {
        if (i > 0) s.solid[i].x = std::max(s.solid[i].x, s.solid[i - 1].x);
        settle(i);
    }
    // A tip that has met the next point's column is that column's foot.
    const auto settleTips = [&] {
        if (tip0 && s.solid[1].x - s.solid[0].x <= kSamePoint) height[0] = inset[1];
        if (tip1 && s.solid[n - 1].x - s.solid[n - 2].x <= kSamePoint) height[n - 1] = inset[n - 2];
        for (const std::size_t i : {std::size_t{0}, n - 1}) s.solid[i].y = base - l.side * height[i];
    };
    settleTips();
    // What still turns an edge's fringe over: first the clear corners line up with solid ones that
    // ordering moved past them, then both go back towards the line.
    bool changed = true;
    for (int sweep = 0; sweep < 3 && changed; ++sweep) {  // moving a corner can turn over the edge before
        changed = false;
        for (std::size_t i = 0; i + 1 < n; ++i) {
            const std::size_t j = i + 1;
            // The two triangles the mesh below draws, whose turn is the other way below the baseline.
            const auto over = [&] {
                const Vec2 s0 = s.solid[i], s1 = s.solid[j], c0 = s.clear[i], c1 = s.clear[j];
                return l.side > 0.f ? flipped(s0, c1, s1) || flipped(s0, c0, c1) : flipped(s0, s1, c1) || flipped(s0, c1, c0);
            };
            for (int step = 0; step < 5 && over(); ++step) {
                changed = true;
                const float keep = step < 4 ? 0.5f : 0.f;
                for (const std::size_t c : {i, j}) {
                    const bool inside = c > 0 && c + 1 < n;
                    if (step == 0) {
                        if (inside) s.clear[c].x = std::clamp(s.solid[c].x, left, right);
                        continue;
                    }
                    if (c >= from && c < to) {
                        s.solid[c] = pt[c] + (s.solid[c] - pt[c]) * keep;
                        settle(c);
                    }
                    if (inside) s.clear[c] = pt[c] + (s.clear[c] - pt[c]) * keep;
                }
            }
        }
        for (std::size_t i = 1; i < n; ++i) s.solid[i].x = std::max(s.solid[i].x, s.solid[i - 1].x);
        settleTips();
    }
    Mesh m{s};
    struct Column {
        std::uint32_t line, lineClear, base, baseClear;
    } before{};
    for (std::size_t i = 0; i < n; ++i) {
        const bool end = i == 0 || i == n - 1, tip = i == 0 ? tip0 : i == n - 1 && tip1;
        const Tip& t = ends[i == 0 ? 0 : 1];
        const Vec2 q = s.solid[i];
        Column c{};
        c.line = m.add({q.x, base - l.side * height[i]}, 1.f);
        c.lineClear = m.add(s.clear[i], 0.f);
        c.base = tip ? c.line : m.add({q.x, base - l.side * inset[i]}, 1.f);
        if (tip && t.joint < 0.f) c.baseClear = c.lineClear;
        else if (end) c.baseClear = m.add(Vec2{pt[i].x, base} + t.base * kFringe, 0.f);
        else c.baseClear = m.add({std::clamp(q.x, baseLeft, baseRight), base + l.side * kFringe}, 0.f);
        if (i > 0) {
            m.quad(before.line, c.line, c.base, before.base);
            m.quad(before.line, c.line, c.lineClear, before.lineClear);
            m.quad(before.base, c.base, c.baseClear, before.baseClear);
        }
        const bool joined = i == 0 ? l.joinFirst : end && l.joinLast;
        if (end && !tip && !joined) {
            m.quad(c.line, c.base, c.baseClear, c.lineClear);
        } else if (end && t.joint >= 0.f) {
            const std::uint32_t joint = m.add(pt[i], t.joint);
            m.tri(c.line, c.lineClear, joint);
            m.tri(c.line, joint, c.baseClear);
        }
        before = c;
    }
}

// ---- Circles, pies and arcs ----

// The unit vector at `a` radians clockwise from the top.
Vec2 onClock(double a) { return {static_cast<float>(std::sin(a)), static_cast<float>(-std::cos(a))}; }

struct Sweep {
    double start = 0, sweep = 0;  // radians, the sweep clockwise and at most one turn
    bool closed = false;
};

// `radiusPx` is the shape's outer radius: a gap under a hundredth of a pixel there is closed.
Sweep sweepOf(float startDeg, float sweepDeg, float radiusPx) {
    constexpr double kDegree = std::numbers::pi / 180.0;
    double start = std::fmod(static_cast<double>(startDeg), 360.0), sweep = static_cast<double>(sweepDeg);
    if ((360.0 - std::fabs(sweep)) * kDegree * static_cast<double>(radiusPx) < 0.01) return {0, 2 * std::numbers::pi, true};
    if (sweep < 0) {
        start += sweep;
        sweep = -sweep;
    }
    return {start * kDegree, sweep * kDegree, false};
}

// A closed ring between the pixel radii ri and ro (at least a pixel apart), or a disc (ri 0). The
// circle starts at the top and every quarter has a point, so it touches its box exactly.
void addRing(Mesh& m, Vec2 c, float ri, float ro) {
    const auto n = static_cast<std::uint32_t>((arcSegments(ro + kFringe, 2.f * kPi) + 3) / 4 * 4);
    // A hole under a pixel wide leaves the pixel at its centre partly covered.
    const bool open = ri >= kFringe;
    std::uint32_t centre = 0;
    if (!open) centre = m.add(c, 1.f - 4.f * ri * ri);
    const bool core = !open && ri <= 0.f;
    const std::uint32_t rows = open ? 4 : core ? 2 : 3;
    const auto base = static_cast<std::uint32_t>(m.s.mesh.size());
    for (std::uint32_t k = 0; k < n; ++k) {
        const Vec2 d = onClock(2 * std::numbers::pi * k / n);
        if (open) m.add(c + d * (ri - kFringe), 0.f);
        if (!core) m.add(c + d * (ri + kFringe), 1.f);
        m.add(c + d * (ro - kFringe), 1.f);
        m.add(c + d * (ro + kFringe), 0.f);
    }
    for (std::uint32_t k = 0; k < n; ++k) {
        const std::uint32_t a = base + k * rows, b = base + (k + 1) % n * rows;
        if (!open) m.tri(centre, a, b);
        for (std::uint32_t i = 0; i + 1 < rows; ++i) m.quad(a + i, a + i + 1, b + i + 1, b + i);
    }
}

// The angle at radius r between a side of a slice and the line half a pixel beside it, at most `most`.
double sideAngle(float r, double most) {
    return std::min(r > kFringe ? std::asin(static_cast<double>(kFringe / r)) : std::numbers::pi / 2, most);
}

// An open ring segment (ri >= 0.5) or slice (ri 0) whose straight sides are anti-aliased too.
void addSector(Mesh& m, Vec2 c, float ri, float ro, const Sweep& w) {
    const double half = w.sweep / 2, gap = std::numbers::pi - half, end = w.start + w.sweep;
    const bool pie = ri < kFringe;
    const float solidOut = ro - kFringe, clearIn = ri - kFringe, clearOut = ro + kFringe;
    // Up to 180 degrees the solid sides meet this far from the centre, and there is nothing solid
    // before that.
    const float sine = std::max(static_cast<float>(std::sin(half)), 1e-6f);
    const float sidesMeet = std::min(kFringe / sine, solidOut * 0.5f);
    const float solidIn = half < std::numbers::pi / 2 ? std::max(ri + kFringe, sidesMeet) : ri + kFringe;
    const int n = arcSegments(clearOut, static_cast<float>(w.sweep));
    const auto at = [&](int k, double shrink, float r) {
        const double t = static_cast<double>(k) / n;
        return c + onClock((w.start + shrink) * (1 - t) + (end - shrink) * t) * r;
    };
    // The solid sides are half a pixel inside, the clear ones half a pixel outside: at most until
    // the two sides meet in the middle of the slice or of the gap.
    const double in0 = sideAngle(solidIn, half), out0 = sideAngle(solidOut, half);
    // (a hole under two pixels wide has no room for its whole fringe)
    const double in1 = -sideAngle(std::max(clearIn, 1.f), gap), out1 = -sideAngle(clearOut, gap);
    std::uint32_t apex = 0, apexClear[2]{};  // the corner at the centre, for the first side and the last
    if (pie) {
        const Vec2 middle = onClock(w.start + half);
        if (half <= std::numbers::pi / 2) {
            apex = m.add(c + middle * sidesMeet, 1.f);
            if (sine >= 0.5f) {
                apexClear[0] = apexClear[1] = m.add(c - middle * (kFringe / sine), 0.f);
            } else {  // too sharp for a point: cut off across the centre, so the sides' fringes keep their width
                apexClear[0] = m.add(c + onClock(w.start - std::numbers::pi / 2) * kFringe, 0.f);
                apexClear[1] = m.add(c + onClock(end + std::numbers::pi / 2) * kFringe, 0.f);
                m.tri(apex, apexClear[0], apexClear[1]);
            }
        } else {  // a notch
            apex = m.add(c + middle * std::min(kFringe * std::min(1.f / sine, 4.f * sine), solidOut * 0.5f), 1.f);
            apexClear[0] = apexClear[1] = m.add(c - middle * std::min(kFringe / sine, clearOut), 0.f);
        }
    }
    std::uint32_t before[4]{};
    for (int k = 0; k <= n; ++k) {
        std::uint32_t row[4]{apexClear[k == n ? 1 : 0], apex, 0, 0};
        if (!pie) {
            row[0] = m.add(at(k, in1, clearIn), 0.f);
            row[1] = m.add(at(k, in0, solidIn), 1.f);
        }
        row[2] = m.add(at(k, out0, solidOut), 1.f);
        row[3] = m.add(at(k, out1, clearOut), 0.f);
        if (k == 0 || k == n) m.quad(row[1], row[2], row[3], row[0]);
        if (k > 0) {
            if (!pie) m.quad(before[0], before[1], row[1], row[0]);
            m.quad(before[1], before[2], row[2], row[1]);
            m.quad(before[2], before[3], row[3], row[2]);
        }
        std::ranges::copy(row, before);
    }
}

// Cuts the mesh's triangles from index `from` on along the line through `c` with unit normal
// `keep`, dropping what is behind it. Points the cut makes on the line are listed in s.reflex.
void cutMesh(Mesh& m, std::size_t from, Vec2 c, Vec2 keep) {
    PainterScratch& s = m.s;
    auto& old = s.triangles;
    old.assign(s.meshIndices.begin() + static_cast<std::ptrdiff_t>(from), s.meshIndices.end());
    s.meshIndices.resize(from);
    s.reflex.clear();
    const auto distance = [&](std::uint32_t v) {
        const float d = dot(s.mesh[v].pos - c, keep);
        return std::fabs(d) < kSamePoint ? 0.f : d;
    };
    for (std::size_t i = 0; i + 2 < old.size(); i += 3) {
        std::uint32_t poly[4]{};
        std::size_t count = 0;
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t a = old[i + k], b = old[i + (k + 1) % 3];
            const float da = distance(a), db = distance(b);
            if (da >= 0.f) poly[count++] = a;
            if ((da > 0.f && db < 0.f) || (da < 0.f && db > 0.f)) {
                // The same end first from both triangles at the edge, so both get the same point.
                const bool swap = b < a;
                const MeshVertex p = s.mesh[swap ? b : a], q = s.mesh[swap ? a : b];
                const float dp = swap ? db : da, dq = swap ? da : db, t = dp / (dp - dq);
                Vec2 at = p.pos + (q.pos - p.pos) * t;
                if (length(at - c) < 0.01f) at = c;  // a stroke that reaches the centre has a point there
                s.mesh.push_back({at, p.coverage + (q.coverage - p.coverage) * t});
                poly[count] = static_cast<std::uint32_t>(s.mesh.size() - 1);
                s.reflex.push_back(poly[count++]);
            }
        }
        if (count >= 3) m.tri(poly[0], poly[1], poly[2]);
        if (count == 4) m.tri(poly[0], poly[2], poly[3]);
    }
}

// An open arc between ri and ro (at least a pixel apart; ri < 0.5 reaches the centre) with round
// or square caps. The second cap mirrors the first in the middle of the gap, where both are cut
// off if they would overlap, so there the two share their points.
void addCappedArc(Mesh& m, Vec2 c, float radius, float hw, const Sweep& w, LineCap cap) {
    PainterScratch& s = m.s;
    const float ri = radius - hw, ro = radius + hw;
    const bool full = ri < kFringe;
    const int n = arcSegments(ro + kFringe, static_cast<float>(w.sweep));
    const std::uint32_t centre = full ? m.add(c, 1.f) : 0;
    std::uint32_t first[4]{}, before[4]{};
    for (int k = 0; k <= n; ++k) {
        const Vec2 d = onClock(w.start + w.sweep * k / n);
        std::uint32_t row[4]{centre, centre, 0, 0};
        if (!full) {
            row[0] = m.add(c + d * (ri - kFringe), 0.f);
        }
        // Where a cap starts, the point its solid part starts at is one of the arc's too.
        if (!full || ((k == 0 || k == n) && ri + kFringe > 0.f)) row[1] = m.add(c + d * (ri + kFringe), 1.f);
        row[2] = m.add(c + d * (ro - kFringe), 1.f);
        row[3] = m.add(c + d * (ro + kFringe), 0.f);
        if (k == 0) std::ranges::copy(row, first);
        for (std::size_t i = 0; k > 0 && i < 3; ++i) m.quad(before[i], before[i + 1], row[i + 1], row[i]);
        std::ranges::copy(row, before);
    }
    const Vec2 out = onClock(w.start), forwards = onClock(w.start + std::numbers::pi / 2);
    const Vec2 at = c + out * radius;
    const std::size_t indicesFrom = s.meshIndices.size();
    std::uint32_t row[4]{first[0], first[1], first[2], first[3]};
    if (full) {  // the stroke's inner edge is past the centre, where the arc has no points
        row[0] = m.add(at - out * (hw + kFringe), 0.f);
        if (row[1] == centre) row[1] = m.add(at - out * (hw - kFringe), 1.f);
    }
    emitCap(
        cap, row, at, out, forwards * -1.f, hw, [&](Vec2 v, float coverage) { return m.add(v, coverage); },
        [&](std::uint32_t i, std::uint32_t j, std::uint32_t k) { m.tri(i, j, k); });
    const double halfGap = std::numbers::pi - w.sweep / 2;
    const Vec2 middle = onClock(w.start - halfGap);
    s.reflex.clear();
    if (halfGap < std::numbers::pi - 1e-3) cutMesh(m, indicesFrom, c, onClock(w.start - halfGap + std::numbers::pi / 2));
    // The mirror image: the arc's own points at the other end, the cut's points as they are.
    auto& twin = s.ringNext;
    const auto count = static_cast<std::uint32_t>(s.mesh.size());
    twin.assign(count, kNone);
    for (std::size_t i = 0; i < 4; ++i) twin[first[i]] = before[i];
    for (const std::uint32_t v : s.reflex) twin[v] = v;
    const std::size_t indicesTo = s.meshIndices.size();
    for (std::size_t i = indicesFrom; i < indicesTo; ++i) {
        const std::uint32_t v = s.meshIndices[i];
        if (twin[v] == kNone) {
            const MeshVertex from = s.mesh[v];
            const Vec2 r = from.pos - c;
            s.mesh.push_back({c + middle * (2.f * dot(r, middle)) - r, from.coverage});
            twin[v] = static_cast<std::uint32_t>(s.mesh.size() - 1);
        }
        s.meshIndices.push_back(twin[v]);
    }
}

}  // namespace

int arcSegments(float radiusPx, float sweep) {
    const float r = std::max(radiusPx, 0.5f);
    // The chord error of a step a is r (1 - cos(a / 2)); below 0.1 px of 2 r it is all one step.
    const float step = 2.f * std::acos(std::max(1.f - 0.1f / r, 0.f));
    const float turns = std::fabs(sweep) / (2.f * kPi);
    const float most = std::ceil(static_cast<float>(kMaxTurnSegments) * turns);
    const float n = step > 0.f ? std::min(std::ceil(std::fabs(sweep) / step), most) : most;
    return std::max(static_cast<int>(n), 1);
}

bool tessellatePolygon(PainterScratch& s, std::span<const Vec2> points, float scale, std::size_t maxConcave) {
    Mesh m{s};
    m.clear();
    auto& p = s.outline;
    p.clear();
    for (Vec2 v : points) {
        const Vec2 q = v * scale;
        if (!finite(q)) return false;
        if (p.empty() || !samePoint(q, p.back())) p.push_back(q);
    }
    while (p.size() > 1 && samePoint(p.back(), p.front())) p.pop_back();
    if (p.size() < 3) return false;
    // All on one line: nothing to fill.
    Vec2 far = p[0];
    for (Vec2 v : p)
        if (length(v - p[0]) > length(far - p[0])) far = v;
    const double span = static_cast<double>(length(far - p[0]));
    double area = 0, off = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        area += turn(p[0], p[i], p[(i + 1) % p.size()]);
        off = std::max(off, std::fabs(turn(p[0], far, p[i])));
    }
    if (!std::isfinite(area) || !std::isfinite(span) || off <= static_cast<double>(kSamePoint) * span) return false;
    if (area < 0) std::ranges::reverse(p);  // clockwise on screen from here on
    const bool convex = convexOutline(p);
    if (!convex) {
        if (points.size() > maxConcave) return false;
        dropStraight(p);
        if (p.size() < 3) return false;
    }
    const std::size_t n = p.size();
    s.inward.resize(n);
    s.outward.resize(n);
    s.inwardBy.assign(n, 1.f);
    s.outwardBy.assign(n, 1.f);
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = p[(i + n - 1) % n], b = p[i], c = p[(i + 1) % n];
        miters(leftNormal(a, b), leftNormal(b, c), convex || turn(a, b, c) > 0,
               std::min(length(b - a), length(c - b)), s.inward[i], s.outward[i]);
    }
    if (convex) {
        s.triangles.clear();
        for (std::uint32_t i = 1; i + 1 < static_cast<std::uint32_t>(n); ++i)
            s.triangles.insert(s.triangles.end(), {0u, i, i + 1});
        float by = kFringe;  // less for a shape thinner than a pixel
        while (by > 0.f && !insetConvex(s, p, by)) by = by > 0.02f ? by * 0.75f : 0.f;
        if (by == 0.f) s.solid.assign(p.begin(), p.end());
        s.clear.resize(n);
        for (std::size_t i = 0; i < n; ++i) s.clear[i] = p[i] + s.outward[i] * kFringe;
    } else {
        // Usually the moved outline is still simple and is cut up itself. Where a part is too thin
        // for that, the original is, and its miters are shortened until no triangle turns over.
        moveOutline(s, p, false);
        if (!clipEars(s, s.solid, false)) {
            clipEars(s, p, true);
            moveOutline(s, p, true);
        }
    }
    for (std::size_t i = 0; i < n; ++i) m.add(s.solid[i], 1.f);
    for (std::size_t i = 0; i < n; ++i) m.add(s.clear[i], 0.f);
    s.meshIndices.assign(s.triangles.begin(), s.triangles.end());
    const auto count = static_cast<std::uint32_t>(n);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t j = (i + 1) % count;
        m.quad(i, j, count + j, count + i);
    }
    return true;
}

bool tessellateArea(PainterScratch& s, std::span<const Vec2> points, float baseline, float scale) {
    Mesh{s}.clear();
    const float base = baseline * scale;
    if (!std::isfinite(base)) return false;
    auto& line = s.polyline;  // in pixels
    line.clear();
    for (Vec2 v : points) {
        const Vec2 q = v * scale;
        if (!finite(q)) return false;
        if (!line.empty() && q.x < line.back().x) continue;
        const std::size_t n = line.size();
        if (n >= 2 && line[n - 1].x == q.x && line[n - 2].x == q.x) line.pop_back();
        if (line.empty() || !samePoint(q, line.back())) line.push_back(q);
    }
    // A vertical step at either end encloses nothing.
    while (line.size() > 1 && line[line.size() - 1].x - line[line.size() - 2].x <= kSamePoint) line.pop_back();
    const auto start = std::ranges::find_if(line, [&](Vec2 v) { return v.x - line.front().x > kSamePoint; });
    if (start == line.end()) return false;
    line.erase(line.begin(), start - 1);

    for (Vec2& v : line)
        if (std::fabs(v.y - base) <= kSamePoint) v.y = base;

    // The line edge by edge between the fine stretches.
    auto& p = s.outline;  // a part of the line with a point wherever it meets the baseline
    const std::size_t last = line.size() - 1;
    const auto addPart = [&](std::size_t from, std::size_t to) {
        if (from == to) return;
        addCrossings(line, from, to, base, p);
        for (std::size_t k = 0; k + 1 < p.size();) {
            const int side = sideOf(p, k, base);
            std::size_t end = k + 1;
            if (side != 0) {
                while (end + 1 < p.size() && p[end].y != base) ++end;
                addLobe(s, p, {k, end, static_cast<float>(side), k == 0 && from > 0, end + 1 == p.size() && to < last}, base);
            }
            k = end;
        }
    };
    auto& fine = s.fine;
    findFineStretches(s, line, fine);
    std::size_t done = 0;
    for (std::size_t i = 0; i < fine.size(); i += 2) {
        addPart(done, fine[i]);
        addFineStretch(s, line, fine[i], fine[i + 1], base);
        done = fine[i + 1];
    }
    addPart(done, last);
    return !s.meshIndices.empty();
}

bool tessellateSector(PainterScratch& s, Vec2 centre, float inner, float outer, float startDeg, float sweepDeg, float scale) {
    Mesh m{s};
    m.clear();
    const Vec2 c = centre * scale;
    float ri = std::max(inner, 0.f) * scale, ro = outer * scale;
    if (!finite(c) || !std::isfinite(inner) || !std::isfinite(ro) || !(ro > 0.f) || !(ri < ro) || !std::isfinite(startDeg) ||
        !std::isfinite(sweepDeg) || sweepDeg == 0.f)
        return false;
    // Thinner than a pixel: a pixel wide, with that much less alpha.
    if (ri > 0.f && ro - ri < 1.f) {
        m.alpha = ro - ri;
        const float middle = (ri + ro) * 0.5f;
        ri = std::max(middle - 0.5f, 0.f);
        ro = middle + 0.5f;
    } else if (ri <= 0.f && ro < 0.5f) {
        m.alpha = 4.f * ro * ro;
        ro = 0.5f;
    }
    const Sweep w = sweepOf(startDeg, sweepDeg, ro);
    if (w.closed) {
        addRing(m, c, ri, ro);
    } else {
        m.alpha *= std::min(1.f, ro * static_cast<float>(w.sweep));
        addSector(m, c, ri, ro, w);
    }
    return true;
}

bool tessellateArc(PainterScratch& s, Vec2 centre, float radius, float startDeg, float sweepDeg, float width, LineCap cap,
                   float scale) {
    Mesh m{s};
    m.clear();
    const Vec2 c = centre * scale;
    const float r = radius * scale, w = width * scale;
    if (!finite(c) || !std::isfinite(r) || !(r > 0.f) || !std::isfinite(w) || !(w > 0.f) || !std::isfinite(startDeg) ||
        !std::isfinite(sweepDeg) || sweepDeg == 0.f)
        return false;
    const Sweep sweep = sweepOf(startDeg, sweepDeg, r + w * 0.5f);
    if (sweep.closed || cap == LineCap::Butt)
        return tessellateSector(s, centre, radius - width * 0.5f, radius + width * 0.5f, startDeg, sweepDeg, scale);
    m.alpha = std::min(w, 1.f);
    addCappedArc(m, c, r, std::max(w, 1.f) * 0.5f, sweep, cap);
    return true;
}

}  // namespace wb::detail
