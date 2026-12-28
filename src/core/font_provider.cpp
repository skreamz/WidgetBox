// FontProvider's default measureFor and shapeFor: the family-only calls, with TextOptions::maxLines
// applied on top of them, so a provider that knows nothing of maxLines still honours it.
#include "widgetbox/font.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"

namespace wb {
namespace {

constexpr std::string_view kEllipsis = "\xE2\x80\xA6";

bool isBlank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// How the lines past opts.maxLines are dropped: the glyphs before byte `start` (the lines before
// the last one shown) are kept; `last` (the last line shown, from byte `lastBegin`, its `length`
// bytes without trailing blanks, plus an ellipsis when `cut`) is shaped alone with `lastOpts`,
// `lines - 1` line pitches down.
struct Clamp {
    std::size_t start = 0, lastBegin = 0, length = 0;
    std::string last;
    TextOptions lastOpts;
    float pitch = 0;
    int lines = 0;
};

class Clamper {
public:
    Clamper(FontProvider& f, std::string_view utf8, std::string_view family, float size, float scale,
            const TextOptions& o)
        : f_(f), utf8_(utf8), family_(family), size_(size), scale_(scale), base_(o) {
        base_.maxLines = 0;
    }

    const TextOptions& base() const { return base_; }

    // nullopt when maxLines changes nothing: unlimited, a text of fewer lines, or exactly that many
    // with a last line that does not overflow.
    std::optional<Clamp> plan(int maxLines) {
        if (maxLines <= 0) return std::nullopt;
        const float pitch = f_.metrics(family_, size_, scale_).lineHeight;
        if (!(pitch > 0) || !std::isfinite(pitch)) return std::nullopt;
        pitch_ = pitch;
        const int total = linesOf(utf8_.size());
        if (total < maxLines) return std::nullopt;
        const bool cut = total > maxLines;
        Clamp c;
        c.pitch = pitch;
        c.lines = maxLines;
        c.start = startOf(maxLines - 1);
        c.lastBegin = c.start;
        if (c.lastBegin < utf8_.size() && utf8_[c.lastBegin] == '\n') ++c.lastBegin;  // the break itself
        const std::size_t end = cut ? std::max(c.lastBegin, startOf(maxLines)) : utf8_.size();
        std::size_t len = end - c.lastBegin;
        while (len > 0 && isBlank(utf8_[c.lastBegin + len - 1])) --len;
        c.length = len;
        c.last.assign(utf8_.substr(c.lastBegin, len));
        c.lastOpts.maxWidth = base_.maxWidth;
        c.lastOpts.elide = true;
        c.lastOpts.direction = directionAt(c.lastBegin);
        c.lastOpts.singleRun = base_.singleRun;
        if (!cut) {
            // Nothing dropped: only an overflowing last line (no wrap) changes, elided as elide does.
            TextOptions natural;
            if (base_.wrap || base_.elide || detail::fitsWidth(f_.measure(c.last, family_, size_, scale_, natural).w,
                                                               base_.maxWidth))
                return std::nullopt;
        } else {
            c.last += kEllipsis;
        }
        return c;
    }

    // The width of the lines before the last one shown.
    float prefixWidth(const Clamp& c) {
        return c.start > 0 ? f_.measure(utf8_.substr(0, c.start), family_, size_, scale_, base_).w : 0.f;
    }

private:
    // The direction of the paragraph that holds byte `at`: a line shaped alone would take its own from
    // its own first letter.
    TextDirection directionAt(std::size_t at) const {
        if (base_.singleRun || base_.direction != TextDirection::Auto) return base_.direction;
        const std::size_t brk = at > 0 ? utf8_.rfind('\n', at - 1) : std::string_view::npos;
        const std::size_t begin = brk == std::string_view::npos ? 0 : brk + 1;
        const std::string_view paragraph = utf8_.substr(begin, utf8_.find('\n', at) - begin);
        if (!detail::needsBidi(paragraph)) return TextDirection::Auto;
        return detail::resolveBidi(paragraph, TextDirection::Auto).base == 1 ? TextDirection::RightToLeft
                                                                             : TextDirection::LeftToRight;
    }

    // The lines utf8_[0, p) is laid out in.
    int linesOf(std::size_t p) {
        const float h = f_.measure(utf8_.substr(0, p), family_, size_, scale_, base_).h;
        return std::isfinite(h) ? static_cast<int>(std::lround(h / pitch_)) : 0;
    }

    // Where line k (from 0) starts: the longest prefix on a code-point boundary that fits k lines.
    // Breaking is greedy, so the line count of a prefix never falls as it grows.
    std::size_t startOf(int k) {
        if (k <= 0) return 0;
        if (bounds_.empty()) {
            for (std::size_t i = 0; i < utf8_.size();) {
                bounds_.push_back(i);
                detail::decodeUtf8(utf8_, i);
            }
            bounds_.push_back(utf8_.size());
        }
        std::size_t lo = 0, hi = bounds_.size() - 1;  // linesOf(bounds_[lo]) <= k holds for lo = 0
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo + 1) / 2;
            if (linesOf(bounds_[mid]) <= k) lo = mid;
            else hi = mid - 1;
        }
        return bounds_[lo];
    }

    FontProvider& f_;
    std::string_view utf8_, family_;
    float size_, scale_;
    TextOptions base_;
    float pitch_ = 0;
    std::vector<std::size_t> bounds_;
};

}  // namespace

// The app's function, and the one that layout calls in its place, which never throws what the app's
// does. It keeps the first such exception.
struct FontProvider::Words {
    WordBreaker app, safe;
    std::exception_ptr error;
};

void FontProvider::setWordBreaker(WordBreaker words) {
    if (!words && !wordBreaker()) return;
    auto next = std::make_shared<Words>();
    if (words_) next->error = words_->error;
    if (words) {
        next->app = std::move(words);
        next->safe = [w = next.get()](std::string_view word, std::vector<std::uint32_t>& breaks) {
            try {
                w->app(word, breaks);
                return;
            } catch (...) {
                if (!w->error) w->error = std::current_exception();
            }
            // As without a word breaker: what comes before such a run changes no break inside it.
            breaks.clear();
            detail::LineBreakState state;
            detail::lineBreaks(word, 0, word.size(), state, nullptr, breaks);
        };
    }
    words_ = std::move(next);
    ++wordsGeneration_;
}

const WordBreaker* FontProvider::wordBreaker() const { return words_ && words_->safe ? &words_->safe : nullptr; }

std::exception_ptr FontProvider::takeWordBreakerError() {
    return words_ ? std::exchange(words_->error, nullptr) : nullptr;
}

const WordBreaker* detail::wordBreakerOf(const FontProvider& f) { return f.wordBreaker(); }

Size FontProvider::measureFor(std::string_view utf8, const FontKey& font, float size, float scale,
                              const TextOptions& opts) {
    if (opts.maxLines <= 0) return measure(utf8, font.family, size, scale, opts);
    Clamper c(*this, utf8, font.family, size, scale, opts);
    const std::optional<Clamp> plan = c.plan(opts.maxLines);
    if (!plan) return measure(utf8, font.family, size, scale, c.base());
    const Size last = measure(plan->last, font.family, size, scale, plan->lastOpts);
    return {std::max(c.prefixWidth(*plan), last.w), static_cast<float>(plan->lines) * plan->pitch};
}

GlyphRun FontProvider::shapeFor(std::string_view utf8, const FontKey& font, float size, float scale,
                                const TextOptions& opts) {
    if (opts.maxLines <= 0) return shape(utf8, font.family, size, scale, opts);
    Clamper c(*this, utf8, font.family, size, scale, opts);
    const std::optional<Clamp> plan = c.plan(opts.maxLines);
    GlyphRun run = shape(utf8, font.family, size, scale, c.base());
    if (!plan) return run;
    const GlyphRun last = shape(plan->last, font.family, size, scale, plan->lastOpts);
    GlyphRun out;
    out.atlas = run.atlas != TextureId::Invalid ? run.atlas : last.atlas;
    out.effect = run.effect;
    const bool pages = !run.pages.empty() || !last.pages.empty();
    const auto pageOf = [](const GlyphRun& r, std::size_t i) { return r.pages.empty() ? r.atlas : r.pages[i]; };
    for (std::size_t i = 0; i < run.dst.size(); ++i) {
        if (run.clusters[i] >= plan->start) continue;
        out.dst.push_back(run.dst[i]);
        out.uv.push_back(run.uv[i]);
        if (pages) out.pages.push_back(pageOf(run, i));
        out.clusters.push_back(run.clusters[i]);
    }
    const float y = static_cast<float>(plan->lines - 1) * plan->pitch;
    for (std::size_t i = 0; i < last.dst.size(); ++i) {
        Rect d = last.dst[i];
        d.y += y;
        out.dst.push_back(d);
        out.uv.push_back(last.uv[i]);
        if (pages) out.pages.push_back(pageOf(last, i));
        // Past the line's own bytes (the ellipsis): the first byte dropped.
        const std::size_t byte = plan->lastBegin + std::min<std::size_t>(last.clusters[i], plan->length);
        out.clusters.push_back(static_cast<std::uint32_t>(byte));
    }
    out.size = {std::max(c.prefixWidth(*plan), last.size.w), static_cast<float>(plan->lines) * plan->pitch};
    out.lineCount = plan->lines;
    out.elided = true;
    return out;
}

}  // namespace wb
