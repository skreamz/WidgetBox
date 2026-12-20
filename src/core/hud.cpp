#include "widgetbox/hud.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/text_cache.hpp"

namespace wb {

// ---- ValueBar ----

namespace {

constexpr std::string_view kValueBarParts[] = {"fill", "lag", "gain"};
constexpr std::size_t kFill = 0, kLag = 1, kGain = 2;

bool validSeconds(float s) { return std::isfinite(s) && s >= 0; }

// Whether a running tween is still in its delay (showing `from`).
bool waiting(const Tween& t) { return !t.done() && t.elapsed < t.delay; }

// Moves a running tween's end to v on its own schedule: in its delay only `to` changes; once
// moving it continues from where it is, arriving when it would have.
void steer(Tween& t, float v) {
    if (waiting(t)) t.to = v;
    else t.retarget(v, t.delay + t.duration - t.elapsed);
}

}  // namespace

float ValueBar::clampValue(float v) const { return std::clamp(v, min_, max_); }

void ValueBar::changed() {
    invalidatePaint();
    // Outside a window nothing would tick: the bars jump (a value given before the bar is
    // added shows at once).
    if (!context()) {
        fill_.snap(value_);
        trail_.snap(value_);
        return;
    }
    if (!fill_.done() || !trail_.done()) startTicking();
}

ValueBar& ValueBar::setRange(float minimum, float maximum) {
    if (!std::isfinite(minimum) || !std::isfinite(maximum) || maximum <= minimum) return *this;
    if (minimum == min_ && maximum == max_) return *this;
    min_ = minimum;
    max_ = maximum;
    value_ = clampValue(value_);
    fill_.snap(value_);
    trail_.snap(value_);
    invalidatePaint();
    return *this;
}

ValueBar& ValueBar::setValue(float v) {
    if (std::isnan(v)) return *this;
    v = clampValue(v);
    if (v == value_) return *this;
    // Asleep through a hold: catch up on the time slept before changing course.
    if (const float slept = wakeTicking(); slept > 0) {
        fill_.advance(slept);
        trail_.advance(slept);
    }
    const bool hit = v < value_;
    value_ = v;
    fill_.easing = trail_.easing = easing_;
    if (hit) {
        // The lag holds at the highest of the two until fillSeconds + lagDelay after this hit.
        const float hold = std::max(trail_.value(), fill_.value());
        fill_.retarget(v, fillSeconds_);
        trail_.from = hold;
        trail_.to = v;
        trail_.duration = lagSeconds_;
        trail_.delay = fillSeconds_ + lagDelay_;
        trail_.elapsed = 0;
    } else {
        // The trail shows the gain at once, unless a lag is still pending above the new value
        // (a heal during a drain): then it stays a lag, ending at v instead.
        if (v >= trail_.value()) trail_.snap(v);
        else steer(trail_, v);
        // The fill catches up after lagDelay. Only hits restart that hold: a fill already
        // heading up (regeneration) keeps its remaining delay, or keeps chasing the value. A
        // fill still draining towards it (a heal during a drain) keeps its pace; one resting
        // above it eases down.
        const float shown = fill_.value();
        const bool running = !fill_.done();
        if (running && fill_.to > shown && v > shown) {
            // Only the end moves: restarting the curve each heal would hold an easing that
            // starts flat on its flat start.
            fill_.to = v;
        } else if (running && fill_.to < shown && v <= shown) {
            steer(fill_, v);
        } else if (shown >= v) {
            fill_.retarget(v, fillSeconds_);
        } else {
            fill_.retarget(v, lagSeconds_, lagDelay_);
        }
    }
    changed();
    return *this;
}

ValueBar& ValueBar::setValueImmediate(float v) {
    if (std::isnan(v)) return *this;
    value_ = clampValue(v);
    fill_.snap(value_);
    trail_.snap(value_);
    invalidatePaint();
    return *this;
}

ValueBar& ValueBar::setTiming(float fillSeconds, float lagDelay, float lagSeconds) {
    if (!validSeconds(fillSeconds) || !validSeconds(lagDelay) || !validSeconds(lagSeconds)) return *this;
    fillSeconds_ = fillSeconds;
    lagDelay_ = lagDelay;
    lagSeconds_ = lagSeconds;
    return *this;
}

ValueBar& ValueBar::setEasing(Easing e) {
    easing_ = e;
    return *this;
}

ValueBar& ValueBar::setFillFrom(Edge e) {
    if (e != edge_) {
        edge_ = e;
        invalidatePaint();
    }
    return *this;
}

Size ValueBar::measure(Size) {
    const Insets pad = style().padding;
    return {160 + pad.left + pad.right, 8 + pad.top + pad.bottom};
}

std::span<const std::string_view> ValueBar::styleParts() const { return kValueBarParts; }

bool ValueBar::tick(float dt) {
    const bool a = fill_.advance(dt);
    const bool b = trail_.advance(dt);
    if (!a && !b) return false;
    // Nothing moves while every running tween is in its delay (the lag's hold, the fill's
    // wait before a heal): sleep until the first one starts, without repainting meanwhile.
    const bool moving = (a && !waiting(fill_)) || (b && !waiting(trail_));
    if (!moving) {
        float wake = std::numeric_limits<float>::infinity();
        if (a) wake = std::min(wake, fill_.delay - fill_.elapsed);
        if (b) wake = std::min(wake, trail_.delay - trail_.elapsed);
        sleepTicking(wake);
    }
    return true;
}

void ValueBar::paintContent(Painter& p) {
    const Rect c = bounds().inset(style().padding);
    if (c.w <= 0 || c.h <= 0) return;
    const float range = max_ - min_;
    auto fraction = [&](float v) { return std::clamp((v - min_) / range, 0.f, 1.f); };
    // The span from fraction a to b (a < b), measured from the fill edge.
    auto span = [&](float a, float b) -> Rect {
        switch (edge_) {
        case Edge::Left: return {c.x + a * c.w, c.y, (b - a) * c.w, c.h};
        case Edge::Right: return {c.x + c.w - b * c.w, c.y, (b - a) * c.w, c.h};
        case Edge::Top: return {c.x, c.y + a * c.h, c.w, (b - a) * c.h};
        case Edge::Bottom: return {c.x, c.y + c.h - b * c.h, c.w, (b - a) * c.h};
        }
        return {};
    };
    // By region: the gain is what the fill has yet to reach below the value (and the trail),
    // the lag what the trail still shows above both the fill and the value.
    // Each bar's box is the content box, its span its extent.
    auto bar = [&](std::size_t part, Rect extent) {
        if (!(extent.w > 0) || !(extent.h > 0)) return;
        const Style& s = partStyle(part);
        const auto slot = static_cast<detail::PartSlot>(part + 1);
        detail::PartEffects fx(p, *this, slot, c, s);
        detail::paintSkinOrFill(p, *this, slot, c, s, s.radius, extent);
    };
    const float f = fraction(fill_.value()), t = fraction(trail_.value()), v = fraction(value_);
    const float gainEnd = std::min(v, t);
    if (gainEnd > f) bar(kGain, span(f, gainEnd));
    const float lagStart = std::max(f, v);
    if (t > lagStart) bar(kLag, span(lagStart, t));
    if (f > 0) bar(kFill, span(0, f));
}

// ---- Counter ----

namespace {

constexpr std::string_view kDigitChars = "0123456789";

// The digits of v (its magnitude), 1 to 19.
int digitCount(std::int64_t v) {
    std::uint64_t m = v < 0 ? 0 - static_cast<std::uint64_t>(v) : static_cast<std::uint64_t>(v);
    int n = 1;
    while (m >= 10) {
        m /= 10;
        ++n;
    }
    return n;
}

// from + (to - from) * e in double, clamped to the int64 range before rounding: 2^63 is the
// first double above INT64_MAX (which a double cannot hold), so the clamp is a comparison.
std::int64_t interpolate(std::int64_t from, std::int64_t to, float e) {
    const auto a = static_cast<double>(from), b = static_cast<double>(to);
    const double v = a + (b - a) * static_cast<double>(e);
    if (std::isnan(v)) return to;
    if (v >= 0x1p63) return std::numeric_limits<std::int64_t>::max();
    if (v <= -0x1p63) return std::numeric_limits<std::int64_t>::min();
    return static_cast<std::int64_t>(std::llround(v));
}

}  // namespace

Counter::Counter(std::int64_t value) : value_(value), displayed_(value), from_(value) {
    reserveText();
    format();
}

void Counter::reserveText() { text_.reserve(prefix_.size() + digits_.size() + suffix_.size()); }

void Counter::format() {
    // 20 bytes hold INT64_MIN; grouped it takes 26 of digits_' 32.
    std::array<char, 24> raw{};
    const auto res = std::to_chars(raw.data(), raw.data() + raw.size(), displayed_);
    const auto n = static_cast<std::size_t>(res.ptr - raw.data());
    std::size_t at = 0, i = 0;
    if (raw[0] == '-') {
        digits_[at++] = '-';
        i = 1;
    }
    const std::size_t digits = n - i;
    for (std::size_t k = 0; i < n; ++i, ++k) {
        if (grouping_ && k > 0 && (digits - k) % 3 == 0) digits_[at++] = ',';
        digits_[at++] = raw[i];
    }
    digitCount_ = at;
    text_.assign(prefix_);
    text_.append(digits_.data(), digitCount_);
    text_.append(suffix_);
}

void Counter::checkReserve() {
    const int need = std::max({reserveDigits_, digitCount(value_), digitCount(displayed_)});
    const bool sign = value_ < 0 || displayed_ < 0;
    if (need > reservedDigits_ || (sign && !reservedSign_)) invalidateLayout();
}

Counter& Counter::setValue(std::int64_t v) {
    if (!context()) return setValueImmediate(v);  // nothing would tick
    if (v == value_) return *this;
    value_ = v;
    from_ = displayed_;
    progress_ = Tween{.from = 0, .to = 1, .duration = seconds_, .delay = 0, .elapsed = 0, .easing = easing_};
    checkReserve();
    if (progress_.done()) {
        displayed_ = value_;
        format();
        invalidatePaint();
    } else {
        startTicking();
    }
    return *this;
}

Counter& Counter::setValueImmediate(std::int64_t v) {
    value_ = from_ = v;
    progress_.snap(1);
    if (displayed_ != v) {
        displayed_ = v;
        format();
        invalidatePaint();
    }
    checkReserve();
    return *this;
}

Counter& Counter::setSeconds(float s) {
    if (validSeconds(s)) seconds_ = s;
    return *this;
}

Counter& Counter::setEasing(Easing e) {
    easing_ = e;
    return *this;
}

Counter& Counter::setGrouping(bool on) {
    if (on == grouping_) return *this;
    grouping_ = on;
    format();
    invalidateLayout();
    return *this;
}

Counter& Counter::setPrefix(std::string s) {
    prefix_ = std::move(s);
    reserveText();
    format();
    invalidateLayout();
    return *this;
}

Counter& Counter::setSuffix(std::string s) {
    suffix_ = std::move(s);
    reserveText();
    format();
    invalidateLayout();
    return *this;
}

Counter& Counter::setReserveDigits(int n) {
    n = std::clamp(n, 1, 19);
    if (n != reserveDigits_) {
        reserveDigits_ = n;
        invalidateLayout();
    }
    return *this;
}

bool Counter::tick(float dt) {
    const bool more = progress_.advance(dt);
    const std::int64_t v = more ? interpolate(from_, value_, progress_.value()) : value_;
    if (v != displayed_) {
        displayed_ = v;
        format();
    }
    return more;
}

Size Counter::measure(Size) {
    if (!context()) return {0, 0};
    const Style& s = style();
    const TextOptions o;
    float digitW = 0, h = 0;
    for (std::size_t i = 0; i < kDigitChars.size(); ++i) {
        const Size d = detail::measureText(*this, kDigitChars.substr(i, 1), o);
        digitW = std::max(digitW, d.w);
        h = std::max(h, d.h);
    }
    const int digits = std::max({reserveDigits_, digitCount(value_), digitCount(displayed_)});
    const bool sign = value_ < 0 || displayed_ < 0;
    reservedDigits_ = digits;
    reservedSign_ = sign;
    float w = static_cast<float>(digits) * digitW;
    const int groups = grouping_ ? (digits - 1) / 3 : 0;
    if (grouping_) w += static_cast<float>(groups) * detail::measureText(*this, ",", o).w;
    if (sign) w += detail::measureText(*this, "-", o).w;
    int pieces = digits + groups + (sign ? 1 : 0);
    for (const std::string* part : {&prefix_, &suffix_}) {
        if (part->empty()) continue;
        const Size t = detail::measureText(*this, *part, o);
        w += t.w;
        h = std::max(h, t.h);
        ++pieces;
    }
    // Each piece is drawn on its own: the letter spacing goes between them (paintContent).
    const float spacing = std::isfinite(s.letterSpacing) ? s.letterSpacing : 0.f;
    w += static_cast<float>(std::max(pieces - 1, 0)) * spacing;
    return {w + s.padding.left + s.padding.right, h + s.padding.top + s.padding.bottom};
}

void Counter::paintContent(Painter& p) {
    Context* ctx = context();
    const Style& s = style();
    if (!ctx || !detail::drawsText(s, s.foreground)) return;
    const Rect c = bounds().inset(s.padding);
    const FontKey font = detail::fontKeyOf(*this);
    const TextOptions o = detail::styledOptions(s, {});
    const float spacing = std::isfinite(s.letterSpacing) ? s.letterSpacing : 0.f;
    TextCache& cache = ctx->textCache();
    FontProvider& fonts = ctx->fonts();
    // Right to left from the content box's right edge: suffix, digits, prefix, the letter spacing
    // between pieces.
    float right = c.x + c.w;
    bool first = true;
    auto draw = [&](std::string_view text) {
        if (text.empty()) return;
        const std::shared_ptr<const GlyphRun> run = cache.shape(fonts, text, font, s.fontSize, p.scale(), o);
        if (!first) right -= spacing;
        first = false;
        right -= run->size.w;
        detail::drawDecoratedRun(p, *ctx, s, {text, font, s.fontSize, o}, *run,
                                 {right, c.y + (c.h - run->size.h) * 0.5f}, s.foreground);
    };
    draw(suffix_);
    for (std::size_t i = digitCount_; i > 0; --i) draw(std::string_view(&digits_[i - 1], 1));
    draw(prefix_);
}

// --- Accessibility ---------------------------------------------------------------------------

void ValueBar::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.range = AccessRange{min_, max_, value_, 0};
    // The spoken value, "NN%" of the range (a few bytes: no allocation). The range is finite
    // with max > min (setRange).
    const double span = static_cast<double>(max_) - static_cast<double>(min_);
    const double f = span > 0 ? (static_cast<double>(value_) - min_) / span : 0;
    const int pct = static_cast<int>(std::lround(std::clamp(std::isnan(f) ? 0.0 : f, 0.0, 1.0) * 100));
    char text[8];
    const std::to_chars_result r = std::to_chars(text, text + sizeof text - 1, pct);
    *r.ptr = '%';
    out.value.assign(text, r.ptr + 1);
}

void Counter::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.value.assign(text_);
}

}  // namespace wb
