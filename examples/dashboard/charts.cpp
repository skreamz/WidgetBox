#include "charts.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <numbers>
#include <utility>
#include <variant>

#include <widgetbox/context.hpp>
#include <widgetbox/font.hpp>
#include <widgetbox/painter.hpp>
#include <widgetbox/text_cache.hpp>
#include <widgetbox/theme.hpp>

#include "data.hpp"

namespace dashboard {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

wb::Color withAlpha(wb::Color c, float alpha) {
    c.a = static_cast<std::uint8_t>(std::clamp(alpha, 0.f, 1.f) * 255.f + 0.5f);
    return c;
}

// Text in the theme's font, positioned by `align` (0 left/top, 0.5 centre, 1 right/bottom) of
// its box around `at`. The run is shaped through the Context's cache, as the built-in widgets do.
// With `keepIn`, the box is moved horizontally to stay inside [keepIn.x, keepIn.x + keepIn.w].
// Returns the box drawn (empty when nothing was). Hand-rolled until Painter draws and measures
// text in a Style (gap 6, batch 5).
wb::Rect drawText(wb::Painter& p, const wb::Widget& w, std::string_view text, wb::Vec2 at, float size, wb::Color c,
                  float alignX = 0, float alignY = 0, std::optional<wb::Rect> keepIn = std::nullopt) {
    wb::Context* ctx = w.context();
    if (!ctx || text.empty()) return {};
    const std::shared_ptr<const wb::GlyphRun> run =
        ctx->textCache().shape(ctx->fonts(), text, w.theme().tokens().fontFamily, size, p.scale(), {});
    wb::Rect box{at.x - run->size.w * alignX, at.y - run->size.h * alignY, run->size.w, run->size.h};
    if (keepIn) box.x = std::max(keepIn->x, std::min(box.x, keepIn->x + keepIn->w - box.w));
    p.glyphRun(*run, {box.x, box.y}, c);
    return box;
}

// A round number at or above v that splits into 4 grid steps (1, 2, 2.5 or 5 times a power of 10).
float niceMax(float v) {
    if (!(v > 0)) return 1;
    const double raw = static_cast<double>(v) / 4.0;
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    const double n = raw / mag;
    const double step = n <= 1 ? 1 : n <= 2 ? 2 : n <= 2.5 ? 2.5 : n <= 5 ? 5 : 10;
    return static_cast<float>(step * mag * 4.0);
}

// The soft area under a polyline down to `baseY`: 2-unit columns of a vertical gradient from
// `top` (scaled by how high the line is in `plot`) to transparent. fillGradient quads snap to
// whole pixels, so neighbouring columns share their edges and never overlap.
void fillArea(wb::Painter& p, std::span<const wb::Vec2> pts, wb::Rect plot, float baseY, wb::Color top) {
    if (pts.size() < 2) return;
    constexpr float kStep = 2;
    const wb::Color clear = withAlpha(top, 0);
    std::size_t j = 0;
    const float x1 = std::min(plot.x + plot.w, pts.back().x);
    for (float x = std::max(plot.x, pts.front().x); x < x1; x += kStep) {
        const float mid = x + kStep * 0.5f;
        while (j + 2 < pts.size() && pts[j + 1].x < mid) ++j;
        const wb::Vec2 a = pts[j], b = pts[j + 1];
        const float t = b.x > a.x ? std::clamp((mid - a.x) / (b.x - a.x), 0.f, 1.f) : 0.f;
        const float y = a.y + (b.y - a.y) * t;
        if (y >= baseY) continue;
        const wb::Color c = withAlpha(top, static_cast<float>(top.a) / 255.f * (baseY - y) / std::max(1.f, plot.h));
        p.fillGradient({x, y, kStep, baseY - y}, c, c, clear, clear);
    }
}

void fillCircle(wb::Painter& p, wb::Vec2 c, float r, wb::Color color) {
    p.fillRoundedRect({c.x - r, c.y - r, 2 * r, 2 * r}, r, color);
}

}  // namespace

ChartColors chartColors(const wb::Theme& theme) {
    const wb::ThemeTokens& k = theme.tokens();
    ChartColors c{};
    if (k.isLight) {
        c.series = {k.palette.primary, wb::Color::fromHex(0x0EA597FF), wb::Color::fromHex(0xE09A10FF),
                    wb::Color::fromHex(0xDB4F96FF), wb::Color::fromHex(0x3B82F6FF)};
        c.grid = {24, 32, 64, 26};
        c.track = {24, 32, 64, 16};
    } else {
        c.series = {k.palette.primary, wb::Color::fromHex(0x2DD4BFFF), wb::Color::fromHex(0xFBBF24FF),
                    wb::Color::fromHex(0xF472B6FF), wb::Color::fromHex(0x60A5FAFF)};
        c.grid = {255, 255, 255, 20};
        c.track = {255, 255, 255, 16};
    }
    c.text = k.palette.textMuted;
    c.strongText = k.palette.text;
    return c;
}

// --- The card grid -------------------------------------------------------------------------

int columnsFor(float width) {
    if (width >= kFourColumns) return 4;
    if (width >= kTwoColumns) return 2;
    return 1;
}

std::vector<wb::Rect> flowCards(std::span<const int> spans, std::span<const float> heights, float width, float gap,
                                float* height) {
    const int cols = columnsFor(width);
    const float cellW = std::max(0.f, (width - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols));
    std::vector<wb::Rect> out(spans.size());
    std::vector<std::size_t> rowStart;  // the first card of each row
    int col = 0;
    float y = 0, rowH = 0;
    auto endRow = [&](std::size_t end) {
        // Every card of the row takes the row's height, so the cards line up.
        for (std::size_t i = rowStart.empty() ? 0 : rowStart.back(); i < end; ++i) out[i].h = rowH;
    };
    for (std::size_t i = 0; i < spans.size(); ++i) {
        const int s = std::clamp(spans[i], 1, cols);
        if (col + s > cols) {
            endRow(i);
            y += rowH + gap;
            col = 0;
            rowH = 0;
        }
        if (col == 0) rowStart.push_back(i);
        const float h = i < heights.size() ? heights[i] : 0.f;
        out[i] = {static_cast<float>(col) * (cellW + gap), y, static_cast<float>(s) * cellW + static_cast<float>(s - 1) * gap, h};
        col += s;
        rowH = std::max(rowH, h);
    }
    endRow(spans.size());
    if (height) *height = spans.empty() ? 0 : y + rowH;
    return out;
}

void CardGrid::addCard(wb::Widget& card, int span, float height) {
    cards_.push_back({&card, span, height});
    spans_.push_back(span);
    heights_.push_back(height);
    invalidateLayout();
}

wb::Size CardGrid::measure(wb::Size available) {
    const float w = std::isfinite(available.w) ? available.w : kFourColumns;
    float h = 0;
    flowCards(spans_, heights_, w, 16, &h);
    return {w, h};
}

void CardGrid::arrange(wb::Rect r) {
    Widget::arrange(r);
    columns_ = columnsFor(r.w);
    const std::vector<wb::Rect> rects = flowCards(spans_, heights_, r.w, 16);
    for (std::size_t i = 0; i < cards_.size(); ++i)
        cards_[i].widget->arrangeCached({r.x + rects[i].x, r.y + rects[i].y, rects[i].w, rects[i].h});
}

// --- Decoration ----------------------------------------------------------------------------

void Backdrop::paintContent(wb::Painter& p) {
    const wb::Rect b = bounds();
    const bool light = theme().tokens().isLight;
    if (light)
        p.fillGradient(b, wb::Color::fromHex(0xF5F6FCFF), wb::Color::fromHex(0xEDEFFAFF),
                       wb::Color::fromHex(0xF7F8FDFF), wb::Color::fromHex(0xEEF3FAFF));
    else
        p.fillGradient(b, wb::Color::fromHex(0x0D1124FF), wb::Color::fromHex(0x131838FF),
                       wb::Color::fromHex(0x0E1327FF), wb::Color::fromHex(0x0A0D1BFF));
    // Blurred blobs behind the KPI row and the charts: the colour the glass cards pick up.
    const ChartColors c = chartColors(theme());
    const float k = light ? 0.55f : 1.0f;
    p.shadow({b.x + b.w * 0.26f, b.y + 30, 340, 190}, 95, 150, {}, withAlpha(c.series[0], 0.42f * k));
    p.shadow({b.x + b.w * 0.66f, b.y + 10, 380, 200}, 100, 160, {}, withAlpha(c.series[1], 0.28f * k));
    p.shadow({b.x + b.w * 0.45f, b.y + b.h * 0.62f, 420, 240}, 120, 190, {}, withAlpha(c.series[3], 0.16f * k));
}

void Dot::paintContent(wb::Painter& p) {
    const wb::Rect b = bounds();
    const wb::Color color = series_ >= 0 ? chartColors(theme()).series[static_cast<std::size_t>(series_) % 5]
                                         : theme().tokens().palette.success;
    const float r = std::min(b.w, b.h) * 0.5f;
    fillCircle(p, b.center(), r, color);
}

// --- Chart ---------------------------------------------------------------------------------

bool Chart::ease(std::vector<float>& shown, std::span<const float> target, float dt) const {
    const wb::Context* ctx = context();
    if (shown.size() != target.size() || !ctx || ctx->reducedMotion()) {
        shown.assign(target.begin(), target.end());
        return false;
    }
    // Fast enough to settle well within a data tick (0.25 s), so the window idles between ticks;
    // a difference under 0.2% of the value (well under a pixel) snaps.
    const float k = 1.f - std::exp(-dt * 24.f);
    bool moving = false;
    for (std::size_t i = 0; i < shown.size(); ++i) {
        const float d = target[i] - shown[i];
        if (std::fabs(d) <= 2e-3f * std::max(1.f, std::fabs(target[i]))) {
            shown[i] = target[i];
            continue;
        }
        shown[i] += d * k;
        moving = true;
    }
    return moving;
}

void Chart::dataChanged() {
    invalidatePaint();
    if (window()) startTicking();
}

bool Chart::tick(float dt) { return step(dt); }

// --- Sparkline -----------------------------------------------------------------------------

void Sparkline::setData(std::span<const float> values) {
    target_.assign(values.begin(), values.end());
    if (shown_.size() != target_.size()) shown_ = target_;
    dataChanged();
}

void Sparkline::paintContent(wb::Painter& p) {
    if (shown_.size() < 2) return;
    const wb::Rect r = bounds().inset({2, 4, 6, 4});
    const auto [lo, hi] = std::minmax_element(shown_.begin(), shown_.end());
    const float span = std::max(1e-3f, *hi - *lo);
    const float minV = *lo - span * 0.1f, maxV = *hi + span * 0.1f;
    pts_.clear();
    for (std::size_t i = 0; i < shown_.size(); ++i)
        pts_.push_back({r.x + r.w * static_cast<float>(i) / static_cast<float>(shown_.size() - 1),
                        r.y + r.h * (1 - (shown_[i] - minV) / (maxV - minV))});
    const wb::Color c = chartColors(theme()).series[static_cast<std::size_t>(series_) % 5];
    fillArea(p, pts_, r, r.y + r.h + 4, withAlpha(c, 0.35f));
    p.strokePolyline(pts_, 2, c);
    fillCircle(p, pts_.back(), 3, c);
}

// --- LineChart -----------------------------------------------------------------------------

LineChart::LineChart() {
    axisLabel_ = [](std::size_t i) { return std::to_string(i); };
    pointLabel_ = axisLabel_;
}

void LineChart::setData(std::span<const float> current, std::span<const float> previous, bool shifted) {
    current_.assign(current.begin(), current.end());
    previous_.assign(previous.begin(), previous.end());
    if (shifted && shownCurrent_.size() == current_.size() && !shownCurrent_.empty()) {
        // Keep the shown values with the buckets they belong to, then slide the new one in.
        shownCurrent_.erase(shownCurrent_.begin());
        shownCurrent_.push_back(current_.back());
        shownPrevious_.erase(shownPrevious_.begin());
        shownPrevious_.push_back(previous_.back());
        const wb::Context* ctx = context();
        if (ctx && !ctx->reducedMotion()) slide_ = {.from = 1, .to = 0, .duration = 0.45f};
    }
    if (shownCurrent_.size() != current_.size()) shownCurrent_ = current_;
    if (shownPrevious_.size() != previous_.size()) shownPrevious_ = previous_;
    tooltipSpotsChanged();
    dataChanged();
}

void LineChart::setLabels(std::function<std::string(std::size_t)> axis,
                          std::function<std::string(std::size_t)> point) {
    axisLabel_ = std::move(axis);
    pointLabel_ = std::move(point);
    invalidatePaint();
}

void LineChart::setPinned(std::optional<std::size_t> index) {
    pinned_ = index;
    invalidatePaint();
}

bool LineChart::step(float dt) {
    const bool a = ease(shownCurrent_, current_, dt);
    const bool b = ease(shownPrevious_, previous_, dt);
    const bool c = slide_.advance(dt);
    return a || b || c;
}

wb::Rect LineChart::plot() const {
    const wb::Rect b = bounds();
    return {b.x + 44, b.y + 10, std::max(0.f, b.w - 52), std::max(0.f, b.h - 36)};
}

float LineChart::scaleMax() const {
    float m = 0;
    for (const float v : current_) m = std::max(m, v);
    for (const float v : previous_) m = std::max(m, v);
    return niceMax(m * 1.05f);
}

float LineChart::xOf(std::size_t i) const {
    const wb::Rect r = plot();
    const std::size_t n = current_.size();
    return n < 2 ? r.x : r.x + r.w * static_cast<float>(i) / static_cast<float>(n - 1);
}

float LineChart::yOf(float v) const {
    const wb::Rect r = plot();
    return r.y + r.h * (1 - std::clamp(v / scaleMax(), 0.f, 1.f));
}

std::optional<std::size_t> LineChart::indexAt(float x) const {
    const std::size_t n = current_.size();
    const wb::Rect r = plot();
    if (n < 2 || r.w <= 0) return std::nullopt;
    const float t = std::clamp((x - r.x) / r.w, 0.f, 1.f);
    return static_cast<std::size_t>(std::lround(t * static_cast<float>(n - 1)));
}

wb::Rect LineChart::pointRect(std::size_t i) const {
    if (i >= shownCurrent_.size()) return {};
    const float x = xOf(i), y = yOf(shownCurrent_[i]);
    return {x - 6, y - 6, 12, 12};
}

std::string LineChart::pointText(std::size_t i) const {
    if (i >= current_.size() || i >= previous_.size()) return {};
    return pointLabel_(i) + "  \xC2\xB7  This period " + grouped(std::llround(current_[i])) + "  \xC2\xB7  Previous " +
           grouped(std::llround(previous_[i]));
}

std::optional<wb::TooltipSpot> LineChart::tooltipAt(wb::Vec2 point) const {
    const wb::Rect r = plot();
    if (point.x < r.x - 8 || point.x > r.x + r.w + 8) return wb::TooltipSpot{};
    const std::optional<std::size_t> i = indexAt(point.x);
    if (!i) return wb::TooltipSpot{};
    return wb::TooltipSpot{pointText(*i), pointRect(*i)};
}

bool LineChart::handleEvent(const wb::Event& e) {
    const auto* pe = std::get_if<wb::PointerEvent>(&e);
    if (!pe) return false;
    std::optional<std::size_t> h = hover_;
    if (pe->action == wb::PointerAction::Move && pe->type != wb::PointerType::Touch) {
        const wb::Rect r = plot();
        h = pe->pos.x >= r.x - 8 && pe->pos.x <= r.x + r.w + 8 ? indexAt(pe->pos.x) : std::nullopt;
    } else if (pe->action == wb::PointerAction::Leave || pe->action == wb::PointerAction::Cancel) {
        h.reset();
    }
    if (h != hover_) {
        hover_ = h;
        invalidatePaint();
    }
    return false;
}

void LineChart::paintContent(wb::Painter& p) {
    const ChartColors c = chartColors(theme());
    const wb::Rect r = plot();
    const std::size_t n = shownCurrent_.size();
    if (r.w <= 0 || r.h <= 0 || n < 2) return;
    const float maxV = scaleMax();
    // The y grid and its labels.
    for (int k = 0; k <= 4; ++k) {
        const float y = std::round(r.y + r.h * (1 - static_cast<float>(k) / 4));
        p.fillRect({r.x, y, r.w, 1}, c.grid);
        dashboard::drawText(p, *this, compact(static_cast<double>(maxV) * k / 4), {r.x - 10, y}, 11, c.text, 1, 0.5f);
    }
    const float dx = r.w / static_cast<float>(n - 1);
    const float slide = slide_.value() * dx;
    // The x labels: every 8th bucket, counted from the newest, sliding with the data, each kept
    // inside the chart (the newest, at the right edge, ends at it rather than past it).
    const wb::Rect b = bounds();
    float left = b.x + b.w, right = b.x;
    for (std::size_t i = (n - 1) % 8; i < n; i += 8) {
        const wb::Rect box = dashboard::drawText(p, *this, axisLabel_(i), {xOf(i) + slide, r.y + r.h + 9}, 11, c.text, 0.5f, 0, b);
        if (box.empty()) continue;
        left = std::min(left, box.x);
        right = std::max(right, box.x + box.w);
    }
    labelExtent_ = right > left ? wb::Rect{left, r.y + r.h + 9, right - left, 1} : wb::Rect{};

    p.pushClip({r.x, r.y - 8, r.w, r.h + 16});
    auto build = [&](const std::vector<float>& v) {
        pts_.clear();
        for (std::size_t i = 0; i < v.size(); ++i) pts_.push_back({xOf(i) + slide, yOf(v[i])});
    };
    build(shownPrevious_);
    p.strokePolyline(pts_, 1.5f, withAlpha(c.series[1], 0.75f));
    build(shownCurrent_);
    fillArea(p, pts_, r, r.y + r.h, withAlpha(c.series[0], 0.42f));
    p.strokePolyline(pts_, 2.5f, c.series[0]);
    p.popClip();

    // The hovered and the pinned bucket: a guide line and both points.
    auto mark = [&](std::size_t i) {
        if (i >= n) return;
        const float x = xOf(i);
        p.fillRect({std::round(x), r.y, 1, r.h}, withAlpha(c.strongText, 0.25f));
        const wb::Color hole = theme().tokens().palette.surface;
        if (i < shownPrevious_.size()) {
            fillCircle(p, {x, yOf(shownPrevious_[i])}, 4.5f, c.series[1]);
            fillCircle(p, {x, yOf(shownPrevious_[i])}, 2, hole);
        }
        fillCircle(p, {x, yOf(shownCurrent_[i])}, 6, c.series[0]);
        fillCircle(p, {x, yOf(shownCurrent_[i])}, 2.5f, hole);
    };
    if (pinned_) mark(*pinned_);
    if (hover_ && hover_ != pinned_) mark(*hover_);
}

// --- BarChart ------------------------------------------------------------------------------

void BarChart::setBars(std::vector<std::string> names, std::span<const float> values) {
    names_ = std::move(names);
    values_.assign(values.begin(), values.end());
    if (shown_.size() != values_.size()) shown_ = values_;
    tooltipSpotsChanged();
    dataChanged();
}

float BarChart::maxValue() const {
    float m = 0;
    for (const float v : values_) m = std::max(m, v);
    return niceMax(m * 1.08f);
}

wb::Rect BarChart::barRect(std::size_t i, float value, float maxV) const {
    const wb::Rect b = bounds();
    const wb::Rect r{b.x, b.y + 22, b.w, std::max(0.f, b.h - 48)};
    const float slot = r.w / static_cast<float>(std::max<std::size_t>(1, values_.size()));
    const float w = std::min(slot * 0.56f, 46.f);
    const float h = r.h * std::clamp(value / maxV, 0.f, 1.f);
    return {r.x + slot * static_cast<float>(i) + (slot - w) * 0.5f, r.y + r.h - h, w, h};
}

std::optional<wb::TooltipSpot> BarChart::tooltipAt(wb::Vec2 point) const {
    const float maxV = maxValue();
    for (std::size_t i = 0; i < values_.size(); ++i) {
        const wb::Rect full = barRect(i, maxV, maxV);
        if (point.x >= full.x - 6 && point.x <= full.x + full.w + 6 && i < names_.size())
            return wb::TooltipSpot{names_[i] + ": $" + grouped(std::llround(values_[i] * 1000)),
                                   barRect(i, values_[i], maxV)};
    }
    return wb::TooltipSpot{};
}

bool BarChart::handleEvent(const wb::Event& e) {
    const auto* pe = std::get_if<wb::PointerEvent>(&e);
    if (!pe) return false;
    std::optional<std::size_t> h = hover_;
    if (pe->action == wb::PointerAction::Move && pe->type != wb::PointerType::Touch) {
        h.reset();
        const float maxV = maxValue();
        for (std::size_t i = 0; i < values_.size(); ++i) {
            const wb::Rect full = barRect(i, maxV, maxV);
            if (pe->pos.x >= full.x - 6 && pe->pos.x <= full.x + full.w + 6) h = i;
        }
    } else if (pe->action == wb::PointerAction::Leave || pe->action == wb::PointerAction::Cancel) {
        h.reset();
    }
    if (h != hover_) {
        hover_ = h;
        invalidatePaint();
    }
    return false;
}

void BarChart::paintContent(wb::Painter& p) {
    if (shown_.empty()) return;
    const ChartColors c = chartColors(theme());
    const float maxV = maxValue();
    const std::size_t top =
        static_cast<std::size_t>(std::max_element(values_.begin(), values_.end()) - values_.begin());
    const wb::Color base = c.series[0];
    const wb::Color muted = wb::lerp(base, theme().tokens().palette.surface, 0.45f);
    for (std::size_t i = 0; i < shown_.size(); ++i) {
        const wb::Rect full = barRect(i, maxV, maxV);
        p.fillRoundedRect(full, 6, c.track);
        const wb::Rect bar = barRect(i, shown_[i], maxV);
        const bool strong = i == top || hover_ == i;
        const wb::Color fill = strong ? base : muted;
        // A rounded top and a lighter cap: a vertical gradient over the rounded bar.
        p.fillRoundedRect(bar, 6, fill);
        if (bar.h > 12)
            p.fillGradient({bar.x, bar.y + 6, bar.w, bar.h - 6}, withAlpha(fill, 0), withAlpha(fill, 0),
                           withAlpha(theme().tokens().palette.surface, 0.18f),
                           withAlpha(theme().tokens().palette.surface, 0.18f));
        dashboard::drawText(p, *this, "$" + compact(static_cast<double>(values_[i]) * 1000), {bar.x + bar.w * 0.5f, bar.y - 5},
                 11, strong ? c.strongText : c.text, 0.5f, 1);
        if (i < names_.size())
            dashboard::drawText(p, *this, names_[i], {bar.x + bar.w * 0.5f, full.y + full.h + 8}, 11, c.text, 0.5f, 0);
    }
}

// --- DonutChart ----------------------------------------------------------------------------

void DonutChart::setSegments(std::vector<std::string> names, std::span<const float> values) {
    names_ = std::move(names);
    values_.assign(values.begin(), values.end());
    if (shown_.size() != values_.size()) shown_ = values_;
    tooltipSpotsChanged();
    dataChanged();
}

DonutChart::Geometry DonutChart::geometry() const {
    const wb::Rect b = bounds();
    Geometry g{};
    float d = 0;
    if (b.w >= b.h * 1.5f) {
        d = std::max(0.f, std::min(b.h, b.w * 0.5f) - 8);
        g.centre = {b.x + d * 0.5f + 4, b.y + b.h * 0.5f};
        g.legend = {b.x + d + 28, b.y, std::max(0.f, b.w - d - 28), b.h};
        g.legendBelow = false;
    } else {
        d = std::max(0.f, std::min(b.w, b.h - 64));
        g.centre = {b.x + b.w * 0.5f, b.y + d * 0.5f + 2};
        g.legend = {b.x, b.y + d + 14, b.w, std::max(0.f, b.h - d - 14)};
        g.legendBelow = true;
    }
    g.thickness = std::clamp(d * 0.15f, 10.f, 26.f);
    g.radius = std::max(0.f, d * 0.5f - g.thickness * 0.5f - 3);
    return g;
}

std::optional<std::size_t> DonutChart::segmentAt(wb::Vec2 p) const {
    const Geometry g = geometry();
    const float dx = p.x - g.centre.x, dy = p.y - g.centre.y;
    const float dist = std::sqrt(dx * dx + dy * dy);
    if (std::fabs(dist - g.radius) > g.thickness * 0.5f + 5) return std::nullopt;
    float total = 0;
    for (const float v : values_) total += v;
    if (!(total > 0)) return std::nullopt;
    // Clockwise from 12 o'clock, in [0, 1).
    float a = std::atan2(dy, dx) / (2 * kPi) + 0.25f;
    a -= std::floor(a);
    float at = 0;
    for (std::size_t i = 0; i < values_.size(); ++i) {
        at += values_[i] / total;
        if (a < at) return i;
    }
    return values_.empty() ? std::nullopt : std::optional<std::size_t>(values_.size() - 1);
}

std::optional<wb::TooltipSpot> DonutChart::tooltipAt(wb::Vec2 point) const {
    const std::optional<std::size_t> i = segmentAt(point);
    if (!i || *i >= names_.size()) return wb::TooltipSpot{};
    float total = 0;
    for (const float v : values_) total += v;
    char pct[16];
    std::snprintf(pct, sizeof pct, "%.1f%%", static_cast<double>(values_[*i] / total * 100));
    return wb::TooltipSpot{names_[*i] + ": " + grouped(std::llround(values_[*i])) + " visits (" + pct + ")",
                           {point.x - 4, point.y - 4, 8, 8}};
}

bool DonutChart::handleEvent(const wb::Event& e) {
    const auto* pe = std::get_if<wb::PointerEvent>(&e);
    if (!pe) return false;
    std::optional<std::size_t> h = hover_;
    if (pe->action == wb::PointerAction::Move && pe->type != wb::PointerType::Touch)
        h = segmentAt(pe->pos);
    else if (pe->action == wb::PointerAction::Leave || pe->action == wb::PointerAction::Cancel)
        h.reset();
    if (h != hover_) {
        hover_ = h;
        invalidatePaint();
    }
    return false;
}

void DonutChart::paintContent(wb::Painter& p) {
    const ChartColors c = chartColors(theme());
    const Geometry g = geometry();
    if (g.radius <= 0) return;
    float total = 0;
    for (const float v : shown_) total += v;
    // The track, then each segment as a thick arc, with a small gap between segments.
    auto arc = [&](float from, float to, float width, wb::Color color) {
        pts_.clear();
        const auto steps = static_cast<int>(std::max(2.f, std::ceil((to - from) / 0.04f)));
        for (int s = 0; s <= steps; ++s) {
            const float a = from + (to - from) * static_cast<float>(s) / static_cast<float>(steps);
            pts_.push_back({g.centre.x + g.radius * std::cos(a), g.centre.y + g.radius * std::sin(a)});
        }
        p.strokePolyline(pts_, width, color);
    };
    arc(0, 2 * kPi + 0.05f, g.thickness, c.track);
    if (total > 0) {
        float at = -kPi / 2;
        const float gap = 0.035f;
        for (std::size_t i = 0; i < shown_.size(); ++i) {
            const float sweep = shown_[i] / total * 2 * kPi;
            if (sweep > 2 * gap)
                arc(at + gap, at + sweep - gap, g.thickness + (hover_ == i ? 6.f : 0.f), c.series[i % 5]);
            at += sweep;
        }
    }
    dashboard::drawText(p, *this, compact(static_cast<double>(total)), {g.centre.x, g.centre.y - 2}, 22, c.strongText, 0.5f, 1);
    dashboard::drawText(p, *this, "visits", {g.centre.x, g.centre.y + 2}, 12, c.text, 0.5f, 0);

    // The legend: a dot, the name and the share, in one column beside the ring or two below it.
    const std::size_t n = std::min(names_.size(), shown_.size());
    const std::size_t perColumn = g.legendBelow ? (n + 1) / 2 : n;
    const float rowH = 22;
    const float colW = g.legendBelow ? g.legend.w / 2 : g.legend.w;
    const float top = g.legendBelow ? g.legend.y
                                    : g.legend.y + (g.legend.h - rowH * static_cast<float>(perColumn)) * 0.5f;
    for (std::size_t i = 0; i < n && perColumn > 0; ++i) {
        const float x = g.legend.x + colW * static_cast<float>(i / perColumn) + (g.legendBelow ? 8.f : 0.f);
        const float y = top + rowH * static_cast<float>(i % perColumn) + rowH * 0.5f;
        fillCircle(p, {x + 5, y}, 5, c.series[i % 5]);
        dashboard::drawText(p, *this, names_[i], {x + 16, y}, 12, hover_ == i ? c.strongText : c.text, 0, 0.5f);
        char pct[16];
        std::snprintf(pct, sizeof pct, "%.0f%%", total > 0 ? static_cast<double>(shown_[i] / total * 100) : 0.0);
        dashboard::drawText(p, *this, pct, {x + colW - (g.legendBelow ? 20.f : 4.f), y}, 12, c.strongText, 1, 0.5f);
    }
}

}  // namespace dashboard
