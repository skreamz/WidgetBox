#include "widgetbox/accessibility.hpp"
#include "access_format.hpp"
#include "widgetbox/minimap.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <utility>

#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/theme.hpp"

namespace wb {

namespace {

constexpr std::string_view kCompassParts[] = {"tick", "label", "marker", "center"};
constexpr detail::PartSlot kTickSlot = 1, kLabelSlot = 2, kMarkerSlot = 3, kCentreSlot = 4;
constexpr float kMinFov = 10, kMaxFov = 360, kMinStep = 1, kMaxStep = 90;
// Tick heights as fractions of the content box's height; widths in layout units.
constexpr float kMinorTick = 0.4f, kMajorTick = 0.7f;
constexpr float kTickW = 1, kCentreW = 2, kDotSize = 6;

std::uint8_t mulChannel(std::uint8_t a, std::uint8_t b) {
    return static_cast<std::uint8_t>((static_cast<unsigned>(a) * b + 127u) / 255u);
}
Color multiply(Color a, Color b) {
    return {mulChannel(a.r, b.r), mulChannel(a.g, b.g), mulChannel(a.b, b.b), mulChannel(a.a, b.a)};
}

// Degrees into [0, 360) (finite input).
double wrap360(double d) {
    double r = std::fmod(d, 360.0);
    if (r < 0) r += 360.0;
    return r >= 360.0 ? 0.0 : r;  // a tiny negative rounds up to 360
}

// Degrees into (-180, 180] (finite input).
double wrap180(double d) {
    const double r = wrap360(d);
    return r > 180.0 ? r - 360.0 : r;
}

}  // namespace

namespace {
constexpr std::array<StringId, 8> kLetters{
    StringId::CompassNorth, StringId::CompassNorthEast, StringId::CompassEast, StringId::CompassSouthEast,
    StringId::CompassSouth, StringId::CompassSouthWest, StringId::CompassWest, StringId::CompassNorthWest};
}  // namespace

Compass::Compass() {
    for (std::size_t i = 0; i < labels_.size(); ++i) labels_[i] = Strings::english(kLetters[i]);
}

const std::array<std::string, 8>& Compass::labels() const {
    if (!labelsSet_ && detail::textOutdated(labelsFrom_, *this)) {
        const Strings& strings = detail::stringsOf(*this);
        for (std::size_t i = 0; i < labels_.size(); ++i) labels_[i] = strings.get(kLetters[i]);
        detail::noteTable(labelsFrom_, *this);
    }
    return labels_;
}

// A caller may still hold what labels() returned.
void Compass::stringsChanged() { labels(); }

Compass& Compass::setHeading(float degrees) {
    if (!std::isfinite(degrees)) return *this;
    const auto h = static_cast<float>(wrap360(degrees));
    const float wrapped = h >= 360.f ? 0.f : h;  // the float rounding of 359.99999...
    if (wrapped == heading_) return *this;
    heading_ = wrapped;
    invalidatePaint();
    return *this;
}

Compass& Compass::setFieldOfView(float degrees) {
    if (std::isnan(degrees)) return *this;
    const float v = std::clamp(degrees, kMinFov, kMaxFov);
    if (v == fov_) return *this;
    fov_ = v;
    invalidatePaint();
    return *this;
}

Compass& Compass::setTickStep(float degrees) {
    if (std::isnan(degrees)) return *this;
    const float v = std::clamp(degrees, kMinStep, kMaxStep);
    if (v == step_) return *this;
    step_ = v;
    invalidatePaint();
    return *this;
}

Compass& Compass::setLabels(std::array<std::string, 8> labels) {
    labelsSet_ = true;  // also when they are the ones shown: from here on they stay
    if (labels == labels_) return *this;
    labels_ = std::move(labels);
    invalidatePaint();
    return *this;
}

Compass::Entry* Compass::find(MarkerId id) {
    auto it = std::ranges::lower_bound(markers_, id, {}, &Entry::id);
    return it != markers_.end() && it->id == id ? &*it : nullptr;
}

const Compass::Entry* Compass::find(MarkerId id) const { return const_cast<Compass*>(this)->find(id); }

MarkerId Compass::addMarker(const CompassMarker& m) {
    const MarkerId id{nextId_++};
    markers_.push_back({id, m});
    invalidatePaint();
    return id;
}

bool Compass::setMarker(MarkerId id, const CompassMarker& m) {
    Entry* e = find(id);
    if (!e) return false;
    e->m = m;
    invalidatePaint();
    return true;
}

bool Compass::setMarkerBearing(MarkerId id, float degrees) {
    Entry* e = find(id);
    if (!e) return false;
    // A NaN replacing a NaN is no change either.
    const bool same = e->m.bearing == degrees || (std::isnan(e->m.bearing) && std::isnan(degrees));
    if (!same) {
        e->m.bearing = degrees;
        invalidatePaint();
    }
    return true;
}

bool Compass::removeMarker(MarkerId id) {
    Entry* e = find(id);
    if (!e) return false;
    markers_.erase(markers_.begin() + (e - markers_.data()));
    invalidatePaint();
    return true;
}

void Compass::clearMarkers() {
    if (markers_.empty()) return;
    markers_.clear();
    invalidatePaint();
}

const CompassMarker* Compass::marker(MarkerId id) const {
    const Entry* e = find(id);
    return e ? &e->m : nullptr;
}

float Compass::bearing(Vec2 from, Vec2 to) {
    const double dx = static_cast<double>(to.x) - static_cast<double>(from.x);
    const double dy = static_cast<double>(to.y) - static_cast<double>(from.y);
    if (!std::isfinite(dx) || !std::isfinite(dy) || (dx == 0 && dy == 0)) return 0;
    // North is -y, and east (+x) is 90.
    const auto b = static_cast<float>(wrap360(std::atan2(dx, -dy) * 180.0 / std::numbers::pi));
    return b >= 360.f ? 0.f : b;
}

Size Compass::measure(Size) {
    const Insets pad = style().padding;
    return {240 + pad.left + pad.right, 28 + pad.top + pad.bottom};
}

std::span<const std::string_view> Compass::styleParts() const { return kCompassParts; }

void Compass::paintContent(Painter& p) {
    const Rect content = bounds().inset(style().padding);
    if (!(content.w > 0) || !(content.h > 0)) return;
    const double cx = static_cast<double>(content.x) + static_cast<double>(content.w) * 0.5;
    const double perDegree = static_cast<double>(content.w) / static_cast<double>(fov_);
    const double half = static_cast<double>(fov_) * 0.5;
    const double heading = heading_;
    const float bottom = content.y + content.h;
    const float majorH = content.h * kMajorTick;
    // The offset of bearing b from the heading in (-180, 180], or NaN outside the field of view.
    auto offsetOf = [heading, half](double b) {
        const double d = wrap180(b - heading);
        return std::fabs(d) <= half ? d : std::numeric_limits<double>::quiet_NaN();
    };
    p.pushClip(content);
    // The labels drawn (at the multiples of 45 within the field of view), each a cached run.
    const Style& ls = partStyle(kLabelSlot - 1);
    Context* ctx = context();
    std::array<std::shared_ptr<const GlyphRun>, 8> runs;
    const std::array<std::string, 8>& letters = labels();
    // The label part's font; its family, else the widget's (its style's, else the theme's).
    FontKey font = detail::fontKeyOf(*this, ls);
    if (ls.fontFamily.empty()) font.family = detail::fontFamilyOf(*this);
    const TextOptions o = detail::styledOptions(ls, {});
    if (ctx && detail::drawsText(ls, ls.foreground) && ls.fontSize > 0) {
        TextCache& cache = ctx->textCache();
        FontProvider& fonts = ctx->fonts();
        for (std::size_t i = 0; i < letters.size(); ++i)
            if (!letters[i].empty() && !std::isnan(offsetOf(45.0 * static_cast<double>(i))))
                runs[i] = cache.shape(fonts, letters[i], font, ls.fontSize, p.scale(), o);
    }
    // A major tick's height: 70%, capped under its label so it never runs into the glyphs.
    auto majorHeight = [&runs, &content, majorH](std::size_t i) {
        return runs[i] ? std::clamp(content.h - runs[i]->size.h, 0.f, majorH) : majorH;
    };
    // 1. Ticks: the multiples of the step in [0, 360).
    const Style& ts = partStyle(kTickSlot - 1);
    if (ts.foreground.a > 0) {
        const double step = step_;
        for (int k = 0;; ++k) {
            const double b = k * step;
            if (b >= 360.0) break;
            const double d = offsetOf(b);
            if (std::isnan(d)) continue;
            const double q = b / 45.0;
            const bool major = std::fabs(q - std::round(q)) < 1e-8;
            const float h =
                major ? majorHeight(static_cast<std::size_t>(std::lround(q)) % runs.size()) : content.h * kMinorTick;
            if (!(h > 0)) continue;
            const auto x = static_cast<float>(cx + d * perDegree);
            p.fillRect({x - kTickW * 0.5f, bottom - h, kTickW, h}, ts.foreground);
        }
    }
    // 2. Labels: centred on the bearing, the run's bottom on its (capped) major tick's top, kept
    // inside the box at the top.
    for (std::size_t i = 0; i < runs.size(); ++i) {
        if (!runs[i]) continue;
        const GlyphRun& run = *runs[i];
        const auto x = static_cast<float>(cx + offsetOf(45.0 * static_cast<double>(i)) * perDegree);
        const float y = std::max(content.y, bottom - majorHeight(i) - run.size.h);
        detail::drawDecoratedRun(p, *ctx, ls, {letters[i], font, ls.fontSize, o}, run, {x - run.size.w * 0.5f, y},
                                 ls.foreground);
    }
    // 3. Markers, in insertion order.
    const float cy = content.y + content.h * 0.5f;
    const Style* markerStyle = nullptr;
    for (const Entry& e : markers_) {
        const CompassMarker& m = e.m;
        if (!std::isfinite(m.bearing)) continue;
        const bool icon = m.icon != TextureId::Invalid;
        const Size sz = icon ? m.size : Size{kDotSize, kDotSize};
        if (!std::isfinite(sz.w) || !std::isfinite(sz.h) || !(sz.w > 0) || !(sz.h > 0)) continue;
        const double d = wrap180(static_cast<double>(m.bearing) - heading);
        if (std::fabs(d) > half && !m.clampToEdge) continue;
        double x = cx + d * perDegree;
        if (m.clampToEdge) {
            const double hw = std::min(static_cast<double>(sz.w) * 0.5, static_cast<double>(content.w) * 0.5);
            x = std::clamp(x, static_cast<double>(content.x) + hw,
                           static_cast<double>(content.x) + static_cast<double>(content.w) - hw);
        }
        const auto px = static_cast<float>(x);
        const Rect box{px - sz.w * 0.5f, cy - sz.h * 0.5f, sz.w, sz.h};
        if (icon) {
            p.image(m.icon, box, m.uv, m.tint);
        } else {
            if (!markerStyle) markerStyle = &partStyle(kMarkerSlot - 1);
            const Color dot = multiply(markerStyle->background, m.tint);
            detail::paintSkinOr(p, *this, kMarkerSlot, box, *markerStyle, dot.a > 0,
                                [&p, box, dot] { p.fillRoundedRect(box, std::min(box.w, box.h) * 0.5f, dot); });
        }
    }
    // 4. The centre mark.
    const Style& cs = partStyle(kCentreSlot - 1);
    if (cs.foreground.a > 0)
        p.fillRect({static_cast<float>(cx) - kCentreW * 0.5f, content.y, kCentreW, content.h}, cs.foreground);
    p.popClip();
}

// --- Accessibility ---------------------------------------------------------------------------

void Compass::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.role = AccessRole::Text;
    if (out.name.empty()) out.name = detail::stringsOf(*this).get(StringId::CompassName);
    detail::headingText(out.value, detail::stringsOf(*this), heading_);
}

}  // namespace wb
