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

    void clear() {
        s.mesh.clear();
        s.meshIndices.clear();
    }
    std::uint32_t add(Vec2 pos, float coverage) {
        s.mesh.push_back({pos, coverage});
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

// Ear-clips the clockwise ring `p` into s.triangles. Unforced, it gives up (false) as soon as the
// ring has no ear, which means it crosses itself; the triangles of a finished run all have the
// ring's own orientation, so none of them overlap. Forced, it always finishes, for a ring that
// crossed itself to begin with, and leaves out the triangles that are turned over.
bool clipEars(PainterScratch& s, const std::vector<Vec2>& p, bool force) {
    const auto n = static_cast<std::uint32_t>(p.size());
    auto& prev = s.ringPrev;
    auto& next = s.ringNext;
    auto& reflex = s.reflex;
    s.triangles.clear();
    prev.resize(n);
    next.resize(n);
    reflex.clear();
    for (std::uint32_t i = 0; i < n; ++i) {
        prev[i] = (i + n - 1) % n;
        next[i] = (i + 1) % n;
        if (turn(p[prev[i]], p[i], p[next[i]]) <= 0) reflex.push_back(i);
    }
    const auto isEar = [&](std::uint32_t i) {
        const Vec2 a = p[prev[i]], b = p[i], c = p[next[i]];
        const double t = turn(a, b, c);
        // Straight: taking it off changes nothing.
        if (std::fabs(t) <= 1e-5 * longestSide(a, b, c)) return true;
        if (t < 0) return false;
        const float x0 = std::min({a.x, b.x, c.x}), x1 = std::max({a.x, b.x, c.x});
        const float y0 = std::min({a.y, b.y, c.y}), y1 = std::max({a.y, b.y, c.y});
        // Only a reflex corner can be inside. Corners only ever turn convex as ears go, so the list
        // sheds those (and the ones taken off, marked by next == self) as it meets them.
        for (std::size_t k = 0; k < reflex.size();) {
            const std::uint32_t r = reflex[k];
            const Vec2 v = p[r];
            if (next[r] == r) {
                reflex[k] = reflex.back();
                reflex.pop_back();
                continue;
            }
            ++k;
            if (v.x < x0 || v.x > x1 || v.y < y0 || v.y > y1 || v == a || v == b || v == c) continue;
            if (turn(a, b, v) >= 0 && turn(b, c, v) >= 0 && turn(c, a, v) >= 0) {
                if (turn(p[prev[r]], v, p[next[r]]) > 0) {
                    reflex[--k] = reflex.back();
                    reflex.pop_back();
                    continue;
                }
                std::swap(reflex[k - 1], reflex[0]);  // what blocks one corner often blocks the next
                return false;
            }
        }
        return true;
    };
    std::uint32_t left = n, at = 0, tried = 0;
    while (left > 3) {
        const bool stuck = tried >= left;
        if (stuck && !force) return false;
        if (!stuck && !isEar(at)) {
            at = next[at];
            ++tried;
            continue;
        }
        const std::uint32_t a = prev[at], c = next[at];
        if (!stuck || turn(p[a], p[at], p[c]) > 0) s.triangles.insert(s.triangles.end(), {a, at, c});
        next[a] = c;
        prev[c] = a;
        next[at] = at;
        --left;
        tried = 0;
        at = next[c];  // moving on spreads the triangles instead of fanning them from one corner
    }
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
    const auto place = [&] {
        s.solid.resize(n);
        s.clear.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            s.solid[i] = p[i] - s.inward[i] * (kFringe * s.inwardBy[i]);
            s.clear[i] = p[i] + s.outward[i] * (kFringe * s.outwardBy[i]);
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
    for (std::uint32_t i = 0; i < n; ++i) s.solid[i] = p[i] - exactMiter(normal[prev[i]], normal[i]) * by;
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
};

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

// Replaces stretches of `line` (left to right) that go up and down several times within a pixel by
// their mean height, which is what the pixels there would show; the columns and fringes of addLobe
// can't be finer than that. The first and last points keep their x. A stretch on both sides of
// `base` has no such mean: false, with the line as it was.
bool averageFineDetail(PainterScratch& s, std::vector<Vec2>& line, float base) {
    const std::size_t n = line.size();
    if (n < 4) return true;
    auto& bends = s.ringPrev;  // the reversals of direction at the points before each one
    bends.assign(n + 1, 0);
    float going = 0.f;
    for (std::size_t i = 0; i < n; ++i) {
        const float d = i + 1 < n ? line[i + 1].y - line[i].y : 0.f;
        bends[i + 1] = bends[i] + (d * going < 0.f ? 1u : 0u);
        if (d != 0.f) going = d;
    }
    if (bends[n] < 2) return true;
    for (const bool write : {false, true}) {
        std::size_t out = 0, end = 0;  // end: past the points within a pixel of point i
        for (std::size_t i = 0; i < n;) {
            while (end < n && line[end].x < line[i].x + 1.f) ++end;
            // The reversals strictly inside [i, end - 1].
            if (end - i < 4 || bends[end - 1] - bends[i + 1] < 2) {
                if (write) line[out++] = line[i];
                ++i;
                continue;
            }
            if (!write) {
                bool above = false, below = false;
                for (std::size_t k = i; k < end; ++k) {
                    above |= line[k].y < base;
                    below |= line[k].y > base;
                }
                if (above && below) return false;
                i = end;
                continue;
            }
            const float x0 = line[i].x, x1 = line[end - 1].x;
            double sum = 0;
            for (std::size_t k = i; k + 1 < end; ++k)
                sum += static_cast<double>(line[k + 1].x - line[k].x) *
                       (static_cast<double>(line[k].y) + static_cast<double>(line[k + 1].y)) * 0.5;
            const float mean = x1 > x0 ? static_cast<float>(sum / static_cast<double>(x1 - x0)) : line[i].y;
            line[out++] = {i == 0 ? x0 : end == n ? x1 : (x0 + x1) * 0.5f, mean};
            i = end;
        }
        if (write) line.resize(out);
    }
    return true;
}

// `line` into `out`, with a point wherever it crosses the baseline.
void addCrossings(const std::vector<Vec2>& line, float base, std::vector<Vec2>& out) {
    out.clear();
    for (Vec2 q : line) {
        if (std::fabs(q.y - base) <= kSamePoint) q.y = base;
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
// sides. Solid corners are inside the line, clear ones outside it, where the first and the last
// stay put.
void swallowEdges(PainterScratch& s, const Vec2* pt, std::size_t n, const std::vector<Vec2>& normal, float base,
                  float side, bool solid, std::vector<Vec2>& out) {
    auto& prev = s.ringPrev;
    auto& next = s.ringNext;
    const auto last = static_cast<std::uint32_t>(n);
    prev.resize(n + 1);
    next.resize(n + 1);
    for (std::uint32_t k = 0; k <= last; ++k) {
        prev[k] = k - 1;
        next[k] = k + 1;
    }
    for (std::uint32_t k = 1; k != last;) {
        const Vec2 along = Vec2{-normal[k].y, normal[k].x} * side;
        if (dot(out[k] - out[k - 1], along) >= -1e-4f) {
            k = next[k];
            continue;
        }
        const std::uint32_t a = prev[k], b = next[k];
        const Vec2 na = normal[a], nb = normal[b];
        const float cross = (na.x * nb.y - na.y * nb.x) * side;
        Vec2 at = (out[k] + out[k - 1]) * 0.5f;
        if (!solid && (a == 0 || b == last)) {
            at = out[a == 0 ? 0 : n - 1];
        } else if (a == 0 && b == last) {
            at = {(pt[0].x + pt[n - 1].x) * 0.5f, base};  // nothing is left
        } else if (solid ? cross > 0.02f : cross < -0.02f) {
            const Vec2 meet = offsetCrossing(pt[a == 0 ? 0 : a - 1], na, pt[b - 1], nb, solid ? -kFringe : kFringe);
            if (length(meet - at) < kMaxMiter) at = meet;
        }
        out[b - 1] = out[a] = at;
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
    const bool tip0 = pt[0].y == base, tip1 = pt[n - 1].y == base;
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
        if (e == 0 ? tip0 : tip1) {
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
    swallowEdges(s, pt, n, normal, base, l.side, true, s.solid);
    swallowEdges(s, pt, n, normal, base, l.side, false, s.clear);
    orderX(s, pt, s.solid, 0, n, l.side < 0.f);  // to the peaks
    // The ends of the clear lines stay where they are: another lobe may share them.
    const float left = std::min(s.clear[0].x, s.clear[n - 1].x), right = std::max(s.clear[0].x, s.clear[n - 1].x);
    for (std::size_t i = 1; i + 1 < n; ++i) s.clear[i].x = std::clamp(s.clear[i].x, left, right);
    const float baseLeft = pt[0].x + (tip0 && ends[0].joint < 0.f ? ends[0].line : ends[0].base).x * kFringe;
    const float baseRight = std::max(baseLeft, pt[n - 1].x + (tip1 && ends[1].joint < 0.f ? ends[1].line : ends[1].base).x * kFringe);
    if (n > 2) orderX(s, pt, s.clear, 1, n - 1, l.side > 0.f);  // to the dips
    // What still turns an edge's fringe over (corners that ordering moved across it) goes back towards
    // the line.
    for (std::size_t i = 0; i + 1 < n; ++i) {
        // Clockwise, clear side on the left: a lobe below the baseline runs right to left.
        const std::size_t a = l.side > 0.f ? i : i + 1, b = l.side > 0.f ? i + 1 : i;
        for (int step = 0; step < 4; ++step) {
            if (!flipped(s.solid[a], s.clear[b], s.solid[b]) && !flipped(s.solid[a], s.clear[a], s.clear[b])) break;
            const float keep = step < 3 ? 0.5f : 0.f;
            for (const std::size_t c : {a, b}) {
                s.solid[c] = pt[c] + (s.solid[c] - pt[c]) * keep;
                if (c > 0 && c + 1 < n) s.clear[c] = pt[c] + (s.clear[c] - pt[c]) * keep;
            }
        }
    }
    // The heights of the solid line and of the solid baseline over the baseline. Where they would
    // cross (an area thinner than a pixel) both are halfway.
    auto &height = s.inwardBy, &inset = s.outwardBy;
    height.resize(n);
    inset.assign(n, kFringe);
    for (std::size_t i = 0; i < n; ++i) {
        if (i > 0) s.solid[i].x = std::max(s.solid[i].x, s.solid[i - 1].x);
        height[i] = (base - s.solid[i].y) * l.side;
        if ((i == 0 && tip0) || (i == n - 1 && tip1)) height[i] = std::max(height[i], 0.f);
        else if (height[i] < inset[i])
            height[i] = inset[i] = std::clamp((height[i] + inset[i]) * 0.5f, 0.f, std::fabs(pt[i].y - base));
    }
    // A tip that has met the next point's column is that column's foot.
    if (tip0 && s.solid[1].x - s.solid[0].x <= kSamePoint) height[0] = inset[1];
    if (tip1 && s.solid[n - 1].x - s.solid[n - 2].x <= kSamePoint) height[n - 1] = inset[n - 2];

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
        if (end && !tip) {
            m.quad(c.line, c.base, c.baseClear, c.lineClear);
        } else if (end && t.joint >= 0.f) {
            const std::uint32_t joint = m.add(pt[i], t.joint);
            m.tri(c.line, c.lineClear, joint);
            m.tri(c.line, joint, c.baseClear);
        }
        before = c;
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

    auto& p = s.outline;  // the line with a point wherever it meets the baseline
    const auto addLobes = [&] {
        for (std::size_t k = 0; k + 1 < p.size();) {
            const int side = sideOf(p, k, base);
            std::size_t end = k + 1;
            if (side != 0) {
                while (end + 1 < p.size() && p[end].y != base) ++end;
                addLobe(s, p, {k, end, static_cast<float>(side)}, base);
            }
            k = end;
        }
    };
    if (averageFineDetail(s, line, base)) {
        addCrossings(line, base, p);
        addLobes();
    } else {
        // Detail too fine to draw on both sides of the baseline (a sound wave): the part above and
        // the part below are averaged and drawn on their own.
        addCrossings(line, base, p);
        line.assign(p.begin(), p.end());
        for (const float side : {1.f, -1.f}) {
            auto& half = s.arc;
            half.assign(line.begin(), line.end());
            for (Vec2& v : half) v.y = side > 0.f ? std::min(v.y, base) : std::max(v.y, base);
            averageFineDetail(s, half, base);
            addCrossings(half, base, p);
            addLobes();
        }
    }
    return !s.meshIndices.empty();
}

}  // namespace wb::detail
