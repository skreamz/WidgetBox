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

// The text laid out without maxLines, and how its last line shown changes: that line (from byte
// `lastBegin`, its `length` bytes without trailing blanks, plus an ellipsis when lines were dropped)
// is shaped alone with `lastOpts`, `lines - 1` line pitches down.
struct Clamp {
    GlyphRun full;
    std::size_t lastBegin = 0, length = 0;
    std::string last;
    TextOptions lastOpts;
    float pitch = 0, width = 0;  // `width`: of the lines before the last one
    int lines = 0;
    bool told = false;  // `full` says which line each quad is in

    bool keeps(std::size_t quad) const { return lineOf(quad) < lines - 1; }
    // Without lines by the middle: a glyph may reach over its line's edges.
    int lineOf(std::size_t quad) const {
        if (told)
            return static_cast<int>(std::ranges::upper_bound(full.lines, quad, {}, &RichLine::glyphEnd) -
                                    full.lines.begin());
        const Rect& d = full.dst[quad];
        const float y = std::floor((d.y + d.h / 2) / pitch);
        return y > 0 ? static_cast<int>(std::min(y, 1e9f)) : 0;
    }
};

class Clamper {
public:
    Clamper(FontProvider& f, std::string_view utf8, std::string_view family, float size, float scale,
            const TextOptions& o)
        : f_(f), utf8_(utf8), family_(family), size_(size), scale_(scale), base_(o) {
        base_.maxLines = 0;
    }

    const TextOptions& base() const { return base_; }

    // nullopt when maxLines changes nothing: unlimited, or a text of no more lines whose last one does
    // not overflow (without wrap).
    std::optional<Clamp> plan(int maxLines) {
        if (maxLines <= 0) return std::nullopt;
        const float pitch = f_.metrics(family_, size_, scale_).lineHeight;
        if (!(pitch > 0) || !std::isfinite(pitch)) return std::nullopt;
        const Size all = f_.measure(utf8_, family_, size_, scale_, base_);
        const int total = std::isfinite(all.h) ? static_cast<int>(std::lround(all.h / pitch)) : 0;
        if (total <= 0) return std::nullopt;
        const bool cut = total > maxLines;
        if (!cut && (base_.wrap || base_.elide || std::isnan(base_.maxWidth) || detail::fitsWidth(all.w, base_.maxWidth)))
            return std::nullopt;
        maxLines = std::min(maxLines, total);
        Clamp c;
        c.full = f_.shape(utf8_, family_, size_, scale_, base_);
        c.pitch = pitch;
        c.told = detail::tellsLines(c.full, static_cast<std::size_t>(total)) &&
                 std::ranges::is_sorted(c.full.lines, {}, &RichLine::glyphEnd);
        c.lines = maxLines;
        c.lastBegin = startOf(c, maxLines - 1);
        const std::size_t end = cut ? std::max(c.lastBegin, startOf(c, maxLines)) : utf8_.size();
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
            if (detail::fitsWidth(f_.measure(c.last, family_, size_, scale_, natural).w, base_.maxWidth))
                return std::nullopt;
        } else {
            c.last += kEllipsis;
        }
        c.width = widthBefore(c);
        return c;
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

    // Where line `k` (from 0) starts, told by the quads around it. Between the last one before the line
    // and the first one from it on there are only line breaks and what shows nothing.
    std::size_t startOf(const Clamp& c, int k) const {
        if (k <= 0) return 0;
        std::size_t before = 0, after = utf8_.size();
        int line = 0;  // of `before`
        for (std::size_t i = 0; i < c.full.dst.size(); ++i) {
            const std::size_t byte = std::min<std::size_t>(c.full.clusters[i], utf8_.size());
            const int at = c.lineOf(i);
            if (at >= k) {
                after = std::min(after, byte);
            } else {
                before = std::max(before, byte);
                line = std::max(line, at);
            }
        }
        // Lines that show nothing end in line breaks, but for the last of them.
        std::size_t start = before;
        for (; line < k; ++line) {
            const std::size_t brk = utf8_.substr(0, after).find('\n', start);
            if (brk == std::string_view::npos) break;
            start = brk + 1;
        }
        if (line == k) return start;
        // The line starts at its first quad, or at invisible characters (a direction mark) before it. A
        // blank has no quad to tell its line by and counts as the end of the line before, so a line that
        // starts with one (after a zero-width space, say) is shown without its room.
        const std::size_t least = std::min(after, before < after ? detail::nextGrapheme(utf8_, before) : after);
        while (after > least && after < utf8_.size()) {
            std::size_t at = after - 1;
            while (at > least && (static_cast<unsigned char>(utf8_[at]) & 0xC0) == 0x80) --at;
            if (isBlank(utf8_[at]) || !detail::isBlank(" " + std::string(utf8_.substr(at, after - at)))) break;
            after = at;
        }
        return after;
    }

    // The width of the lines before the last one shown.
    float widthBefore(const Clamp& c) const {
        if (c.lastBegin == 0) return 0;
        float right = 0;
        for (std::size_t i = 0; i < c.full.dst.size(); ++i)
            if (c.keeps(i)) right = std::max(right, c.full.dst[i].x + c.full.dst[i].w);
        // At least as far as their quads go. What their text measures also has the room that no quad
        // covers, but laid out alone it can break elsewhere (a word breaker sees less of a run), so it
        // counts up to the width of the whole text only.
        const float w = f_.measure(utf8_.substr(0, c.lastBegin), family_, size_, scale_, base_).w;
        return std::max(std::min(w, c.full.size.w), std::min(right, c.full.size.w));
    }

    FontProvider& f_;
    std::string_view utf8_, family_;
    float size_, scale_;
    TextOptions base_;
};

}  // namespace

// The app's function, and the one that layout calls in its place, which never throws what the app's
// does. Layout holds a pointer to `safe`, so while the app's function runs only that one is replaced.
struct FontProvider::Words {
    struct State {
        std::shared_ptr<const WordBreaker> app;  // null without one
        std::exception_ptr error;                // the first that it threw
        int running = 0;

        void run(std::string_view word, std::vector<std::uint32_t>& breaks) {
            // Held: the function may take itself away.
            if (const std::shared_ptr<const WordBreaker> held = app) {
                struct Count {
                    int& n;
                    explicit Count(int& c) : n(c) { ++n; }
                    ~Count() { --n; }
                } count(running);
                try {
                    (*held)(word, breaks);
                    return;
                } catch (...) {
                    if (!error) error = std::current_exception();
                }
            }
            // As without a word breaker: what comes before such a run changes no break inside it.
            breaks.clear();
            detail::LineBreakState s;
            detail::lineBreaks(word, 0, word.size(), s, nullptr, breaks);
        }
    };
    std::shared_ptr<State> state = std::make_shared<State>();
    // Owns the state: a provider may hand a copy to another one.
    WordBreaker safe = [s = state](std::string_view word, std::vector<std::uint32_t>& breaks) { s->run(word, breaks); };
};

void FontProvider::setWordBreaker(WordBreaker words) {
    if (!words && !wordBreaker()) return;
    std::shared_ptr<const WordBreaker> app;
    if (words) app = std::make_shared<const WordBreaker>(std::move(words));
    if (!wordBreakerRuns()) {
        auto next = std::make_shared<Words>();
        if (words_) next->state->error = words_->state->error;
        words_ = std::move(next);
    }
    words_->state->app = std::move(app);
    ++wordsGeneration_;
}

bool FontProvider::wordBreakerRuns() const { return words_ && words_->state->running > 0; }

const WordBreaker* FontProvider::wordBreaker() const {
    return words_ && words_->state->app ? &words_->safe : nullptr;
}

std::exception_ptr FontProvider::takeWordBreakerError() {
    return words_ ? std::exchange(words_->state->error, nullptr) : nullptr;
}

const WordBreaker* detail::wordBreakerOf(const FontProvider& f) { return f.wordBreaker(); }

Size FontProvider::measureFor(std::string_view utf8, const FontKey& font, float size, float scale,
                              const TextOptions& opts) {
    if (opts.maxLines <= 0) return measure(utf8, font.family, size, scale, opts);
    Clamper c(*this, utf8, font.family, size, scale, opts);
    const std::optional<Clamp> plan = c.plan(opts.maxLines);
    if (!plan) return measure(utf8, font.family, size, scale, c.base());
    const Size last = measure(plan->last, font.family, size, scale, plan->lastOpts);
    return {std::max(plan->width, last.w), static_cast<float>(plan->lines) * plan->pitch};
}

GlyphRun FontProvider::shapeFor(std::string_view utf8, const FontKey& font, float size, float scale,
                                const TextOptions& opts) {
    if (opts.maxLines <= 0) return shape(utf8, font.family, size, scale, opts);
    Clamper c(*this, utf8, font.family, size, scale, opts);
    const std::optional<Clamp> plan = c.plan(opts.maxLines);
    if (!plan) return shape(utf8, font.family, size, scale, c.base());
    const GlyphRun& run = plan->full;
    const GlyphRun last = shape(plan->last, font.family, size, scale, plan->lastOpts);
    GlyphRun out;
    out.atlas = run.atlas != TextureId::Invalid ? run.atlas : last.atlas;
    out.effect = run.effect;
    const bool pages = !run.pages.empty() || !last.pages.empty();
    const bool pictures = !run.colorGlyphs.empty() || !last.colorGlyphs.empty();
    const auto pictureOf = [](const GlyphRun& r, std::size_t i) {
        return i < r.colorGlyphs.size() ? r.colorGlyphs[i] : std::uint8_t{0};
    };
    const auto pageOf = [](const GlyphRun& r, std::size_t i) { return r.pages.empty() ? r.atlas : r.pages[i]; };
    for (std::size_t i = 0; i < run.dst.size(); ++i) {
        if (!plan->keeps(i)) continue;
        out.dst.push_back(run.dst[i]);
        out.uv.push_back(run.uv[i]);
        if (pages) out.pages.push_back(pageOf(run, i));
        if (pictures) out.colorGlyphs.push_back(pictureOf(run, i));
        out.clusters.push_back(run.clusters[i]);
    }
    const float y = static_cast<float>(plan->lines - 1) * plan->pitch;
    for (std::size_t i = 0; i < last.dst.size(); ++i) {
        Rect d = last.dst[i];
        d.y += y;
        out.dst.push_back(d);
        out.uv.push_back(last.uv[i]);
        if (pages) out.pages.push_back(pageOf(last, i));
        if (pictures) out.colorGlyphs.push_back(pictureOf(last, i));
        // Past the line's own bytes (the ellipsis): the first byte dropped.
        const std::size_t byte = plan->lastBegin + std::min<std::size_t>(last.clusters[i], plan->length);
        out.clusters.push_back(static_cast<std::uint32_t>(byte));
    }
    if (std::ranges::count(out.colorGlyphs, 0) == std::ssize(out.colorGlyphs)) out.colorGlyphs.clear();
    out.size = {std::max(plan->width, last.size.w), static_cast<float>(plan->lines) * plan->pitch};
    out.lineCount = plan->lines;
    if (plan->told) {
        // The quads kept are those of the lines before the last one shown.
        out.lines.assign(run.lines.begin(), run.lines.begin() + (plan->lines - 1));
        out.lines.push_back({last.size.w, static_cast<std::uint32_t>(out.dst.size()),
                             plan->lastOpts.direction == TextDirection::RightToLeft});
    }
    out.elided = true;
    return out;
}

}  // namespace wb
