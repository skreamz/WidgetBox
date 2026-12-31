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

#include "access_format.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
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
    invalidateDrawnPaint();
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
    // Asleep through a hold, or hidden while the app rested: catch up on that time before
    // changing course.
    float past = wakeTicking();
    if (const float rest = unseenRest() - ahead_; rest > 0) {
        past += rest;
        ahead_ += rest;
    }
    if (past > 0) {
        fill_.advance(past);
        trail_.advance(past);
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
    invalidateDrawnPaint();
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

Edge ValueBar::fillFrom() const { return edge_.value_or(detail::rtl(*this) ? Edge::Right : Edge::Left); }

Size ValueBar::measure(Size) {
    const Insets pad = style().padding;
    return {160 + pad.left + pad.right, 8 + pad.top + pad.bottom};
}

std::span<const std::string_view> ValueBar::styleParts() const { return kValueBarParts; }

bool ValueBar::tick(float dt) {
    if (ahead_ > 0) dt = std::max(0.f, dt - std::exchange(ahead_, 0.f));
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
    const Rect c = detail::paddedBox(*this, style().padding);
    if (c.w <= 0 || c.h <= 0) return;
    const Edge edge = fillFrom();
    const float range = max_ - min_;
    auto fraction = [&](float v) { return std::clamp((v - min_) / range, 0.f, 1.f); };
    // The span from fraction a to b (a < b), measured from the fill edge.
    auto span = [&](float a, float b) -> Rect {
        switch (edge) {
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
constexpr std::uint32_t kPow10[] = {1, 10, 100, 1000, 10000, 100000, 1000000};

// The decimal digits of m, 1 to 20.
int digitCount(std::uint64_t m) {
    int n = 1;
    while (m >= 10) {
        m /= 10;
        ++n;
    }
    return n;
}

std::uint64_t magnitude(std::int64_t v) {
    return v < 0 ? 0 - static_cast<std::uint64_t>(v) : static_cast<std::uint64_t>(v);
}

// v rounded half away from zero, clamped to the int64 range: 2^63 is the first double above
// INT64_MAX (which a double cannot hold), so the clamp is a comparison. NaN gives fallback.
std::int64_t roundClamped(double v, std::int64_t fallback) {
    if (std::isnan(v)) return fallback;
    if (v >= 0x1p63) return std::numeric_limits<std::int64_t>::max();
    if (v <= -0x1p63) return std::numeric_limits<std::int64_t>::min();
    return static_cast<std::int64_t>(std::llround(v));
}

}  // namespace

Counter::Counter(std::int64_t value)
    : target_(static_cast<double>(value)), shown_(target_), from_(target_), value_(value), displayed_(value) {
    reserveText();
    targetParts_ = split(target_, value_, false);
    refresh(false, true);
}

void Counter::reserveText() {
    // The longest body: a sign, 20 digits with 6 group separators, the decimal separator and 6
    // decimals (a time takes fewer pieces).
    text_.reserve(prefix_.size() + suffix_.size() + 1 + 20 + 6 * groupSeparator_.size() +
                  decimalSeparator_.size() + kMaxDecimals + 8);
}

void Counter::followRegion() {
    const Region& r = detail::regionOf(*this);
    std::string_view group = groupSet_ ? groupSeparator_ : r.groupSeparator;
    std::string_view decimal = decimalSet_ ? decimalSeparator_ : r.decimalSeparator;
    // One mark never stands for both, by the region's own rule; what the app set wins.
    if (group == decimal && grouping_ && time_ == CounterTime::Off) {
        const std::string_view other = group == "." ? "," : ".";
        if (!groupSet_) group = other;
        else if (!decimalSet_) decimal = other;
    }
    if (group == groupSeparator_ && decimal == decimalSeparator_) return;
    // Only the region's is assigned: one that the app set is its own view.
    if (!groupSet_) groupSeparator_ = group;
    if (!decimalSet_) decimalSeparator_ = decimal;
    reserveText();
    format();
}

void Counter::stringsChanged() {
    Widget::stringsChanged();
    followRegion();
}

Counter::Parts Counter::split(double x, std::int64_t rounded, bool counting) const {
    const int places = time_ == CounterTime::Off ? decimals_ : time_ == CounterTime::MinSecMillis ? 3 : 0;
    // Whole numbers (and every double from 2^53, which has no fraction) come from the int64, so an
    // integer given to setValue shows exactly.
    if ((time_ == CounterTime::Off && places == 0) || !(std::abs(x) < 0x1p53))
        return {.negative = rounded < 0, .whole = magnitude(rounded), .fraction = 0};
    const bool truncate = counting && (time_ == CounterTime::MinSec || time_ == CounterTime::HourMinSec);
    const double m = std::abs(x);
    const auto pow = static_cast<double>(kPow10[places]);
    std::uint64_t whole = 0;
    std::uint32_t fraction = 0;
    if (const double total = m * pow; total < 0x1p53) {
        // The value in units of the last place, rounded as a whole (half away from zero) and then
        // split, so a half the double holds a hair under (59.9995, 1.995) rounds as its neighbours
        // do and carries into the seconds, minutes or hours.
        const auto units = static_cast<std::uint64_t>(truncate ? std::floor(total) : std::round(total));
        whole = units / kPow10[places];
        fraction = static_cast<std::uint32_t>(units % kPow10[places]);
    } else {
        const double w = std::floor(m);
        const double scaled = (m - w) * pow;
        whole = static_cast<std::uint64_t>(w);
        fraction = static_cast<std::uint32_t>(truncate ? std::floor(scaled) : std::floor(scaled + 0.5));
        if (fraction >= kPow10[places]) {
            ++whole;
            fraction = 0;
        }
    }
    return {.negative = x < 0 && (whole != 0 || fraction != 0), .whole = whole, .fraction = fraction};
}

int Counter::leadDigits(const Parts& p) const {
    switch (time_) {
        case CounterTime::Off: return digitCount(p.whole);
        case CounterTime::MinSec:
        case CounterTime::MinSecMillis: return digitCount(p.whole / 60);
        case CounterTime::HourMinSec: return digitCount(p.whole / 3600);
    }
    return 1;
}

void Counter::refresh(bool counting, bool force) {
    const Parts p = split(shown_, displayed_, counting);
    if (!force && p == shownParts_) return;
    shownParts_ = p;
    format();
}

void Counter::format() {
    text_.assign(prefix_);
    pieceCount_ = 0;
    auto piece = [&](std::string_view s) {
        if (s.empty() || pieceCount_ == kMaxPieces) return;
        pieceStart_[pieceCount_++] = text_.size();
        text_.append(s);
    };
    // n's digits, zero-padded to width, with group separators when grouped.
    auto digits = [&](std::uint64_t n, int width, bool grouped) {
        std::array<char, 24> raw{};
        const auto res = std::to_chars(raw.data(), raw.data() + raw.size(), n);
        const auto len = static_cast<std::size_t>(res.ptr - raw.data());
        for (std::size_t pad = len; pad < static_cast<std::size_t>(width); ++pad) piece("0");
        for (std::size_t k = 0; k < len; ++k) {
            if (grouped && k > 0 && (len - k) % 3 == 0) piece(groupSeparator_);
            piece(std::string_view(&raw[k], 1));
        }
    };
    const Parts& p = shownParts_;
    if (p.negative) piece("-");
    switch (time_) {
        case CounterTime::Off:
            digits(p.whole, 1, groups());
            if (decimals_ > 0) {
                piece(decimalSeparator_);
                digits(p.fraction, decimals_, false);
            }
            break;
        case CounterTime::MinSec:
        case CounterTime::MinSecMillis:
            digits(p.whole / 60, 1, false);
            piece(":");
            digits(p.whole % 60, 2, false);
            if (time_ == CounterTime::MinSecMillis) {
                piece(decimalSeparator_);
                digits(p.fraction, 3, false);
            }
            break;
        case CounterTime::HourMinSec:
            digits(p.whole / 3600, 1, false);
            piece(":");
            digits(p.whole / 60 % 60, 2, false);
            piece(":");
            digits(p.whole % 60, 2, false);
            break;
    }
    bodyEnd_ = text_.size();
    text_.append(suffix_);
}

void Counter::checkReserve() {
    const int need = std::max({reserveDigits_, leadDigits(targetParts_), leadDigits(shownParts_)});
    const bool sign = targetParts_.negative || shownParts_.negative;
    if (need <= reservedDigits_ && (!sign || reservedSign_)) return;
    if (!context() || drawn()) invalidateLayout();
    else invalidateUndrawnLayout();
}

void Counter::setTarget(double v, std::int64_t exact) {
    // Hidden while the app rested: the count goes on to where it would be by now.
    if (const float rest = unseenRest() - ahead_; rest > 0) {
        ahead_ += rest;
        countOn(rest);
    }
    target_ = v;
    value_ = exact;
    targetParts_ = split(target_, value_, false);
    if (!context()) {  // nothing would tick
        snapToTarget();
        return;
    }
    // From the displayed value: a whole number counts from the integer shown.
    from_ = time_ == CounterTime::Off && decimals_ == 0 ? static_cast<double>(displayed_) : shown_;
    progress_ = Tween{.from = 0, .to = 1, .duration = seconds_, .delay = 0, .elapsed = 0, .easing = easing_};
    if (progress_.done()) {
        shown_ = target_;
        displayed_ = value_;
        refresh(false, false);
        invalidateDrawnPaint();
    } else {
        startTicking();
    }
    checkReserve();
}

void Counter::snapToTarget() {
    shown_ = from_ = target_;
    displayed_ = value_;
    progress_.snap(1);
    const Parts before = shownParts_;
    refresh(false, false);
    if (!(shownParts_ == before)) invalidateDrawnPaint();
    checkReserve();
}

Counter& Counter::setValue(std::int64_t v) {
    const auto d = static_cast<double>(v);
    if (v == value_ && d == target_) return *this;
    setTarget(d, v);
    return *this;
}

Counter& Counter::setValueImmediate(std::int64_t v) {
    target_ = static_cast<double>(v);
    value_ = v;
    targetParts_ = split(target_, value_, false);
    snapToTarget();
    return *this;
}

Counter& Counter::setNumber(double v) {
    if (std::isnan(v)) return *this;
    v = std::clamp(v, -0x1p63, 0x1p63);
    if (v == target_) return *this;
    setTarget(v, roundClamped(v, value_));
    return *this;
}

Counter& Counter::setNumberImmediate(double v) {
    if (std::isnan(v)) return *this;
    target_ = std::clamp(v, -0x1p63, 0x1p63);
    value_ = roundClamped(target_, value_);
    targetParts_ = split(target_, value_, false);
    snapToTarget();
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
    followRegion();
    format();
    invalidateLayout();
    return *this;
}

Counter& Counter::setGroupSeparator(std::string s) {
    groupSet_ = true;
    groupSeparator_ = std::move(s);
    followRegion();
    reserveText();
    format();
    invalidateLayout();
    return *this;
}

Counter& Counter::setDecimalSeparator(std::string s) {
    decimalSet_ = true;
    decimalSeparator_ = std::move(s);
    followRegion();
    reserveText();
    format();
    invalidateLayout();
    return *this;
}

Counter& Counter::setDecimals(int n) {
    n = std::clamp(n, 0, kMaxDecimals);
    if (n == decimals_) return *this;
    decimals_ = n;
    targetParts_ = split(target_, value_, false);
    refresh(!progress_.done(), true);
    invalidateLayout();
    return *this;
}

Counter& Counter::setTimeFormat(CounterTime t) {
    if (t == time_) return *this;
    time_ = t;
    followRegion();
    targetParts_ = split(target_, value_, false);
    refresh(!progress_.done(), true);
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
    if (ahead_ > 0) dt = std::max(0.f, dt - std::exchange(ahead_, 0.f));
    return countOn(dt);
}

bool Counter::countOn(float dt) {
    const bool more = progress_.advance(dt);
    if (more) {
        const double v = from_ + (target_ - from_) * static_cast<double>(progress_.value());
        shown_ = std::isnan(v) ? target_ : v;
        displayed_ = roundClamped(shown_, value_);
    } else {
        shown_ = target_;
        displayed_ = value_;
    }
    refresh(more, false);
    return more;
}

Size Counter::measure(Size) {
    if (!context()) return {0, 0};
    followRegion();  // made before it was in a window
    const Style& s = style();
    const TextOptions o;
    float digitW = 0, h = 0;
    for (std::size_t i = 0; i < kDigitChars.size(); ++i) {
        const Size d = detail::measureText(*this, kDigitChars.substr(i, 1), o);
        digitW = std::max(digitW, d.w);
        h = std::max(h, d.h);
    }
    const int digits = std::max({reserveDigits_, leadDigits(targetParts_), leadDigits(shownParts_)});
    const bool sign = targetParts_.negative || shownParts_.negative;
    reservedDigits_ = digits;
    reservedSign_ = sign;
    float w = static_cast<float>(digits) * digitW;
    int pieces = digits + (sign ? 1 : 0);
    // A separator of the given text, then n fixed digits.
    auto field = [&](std::string_view separator, int n) {
        if (!separator.empty()) {
            w += detail::measureText(*this, separator, o).w;
            ++pieces;
        }
        w += static_cast<float>(n) * digitW;
        pieces += n;
    };
    switch (time_) {
        case CounterTime::Off:
            if (groups()) {
                const int n = (digits - 1) / 3;
                w += static_cast<float>(n) * detail::measureText(*this, groupSeparator_, o).w;
                pieces += n;
            }
            if (decimals_ > 0) field(decimalSeparator_, decimals_);
            break;
        case CounterTime::MinSec: field(":", 2); break;
        case CounterTime::MinSecMillis:
            field(":", 2);
            field(decimalSeparator_, 3);
            break;
        case CounterTime::HourMinSec:
            field(":", 2);
            field(":", 2);
            break;
    }
    if (sign) w += detail::measureText(*this, "-", o).w;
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
    // Right to left only the padding changes sides: a number reads left to right in every script, and its
    // last digit stays at the right edge while it counts.
    const Rect c = detail::paddedBox(*this, s.padding);
    const FontKey font = detail::fontKeyOf(*this);
    const TextOptions o = detail::styledOptions(s, {});
    const float spacing = std::isfinite(s.letterSpacing) ? s.letterSpacing : 0.f;
    TextCache& cache = ctx->textCache();
    FontProvider& fonts = ctx->fonts();
    // Drawn from the content box's right edge leftwards: suffix, digits and separators, prefix, the
    // letter spacing between pieces.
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
    const std::string_view all = text_;
    for (std::size_t i = pieceCount_; i > 0; --i) {
        const std::size_t end = i == pieceCount_ ? bodyEnd_ : pieceStart_[i];
        draw(all.substr(pieceStart_[i - 1], end - pieceStart_[i - 1]));
    }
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
    detail::percentText(out.value, detail::stringsOf(*this), pct);
}

void Counter::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.value.assign(text_);
}

}  // namespace wb
