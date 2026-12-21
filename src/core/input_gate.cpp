// The edit gate (input_gate.hpp) and the ready-made input filters (InputFilter).
#include "input_gate.hpp"

#include <algorithm>
#include <utility>

#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/input_filter.hpp"

namespace wb {

namespace {

bool isDigit(char32_t c) { return c >= U'0' && c <= U'9'; }
bool isAsciiLetter(char32_t c) { return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z'); }

// Unicode White_Space.
bool isWhiteSpace(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

}  // namespace

std::function<bool(char32_t)> InputFilter::digits() { return isDigit; }

std::function<bool(char32_t)> InputFilter::decimal() {
    return [](char32_t c) { return isDigit(c) || c == U'.' || c == U',' || c == U'-'; };
}

std::function<bool(char32_t)> InputFilter::alphanumeric() {
    return [](char32_t c) { return isDigit(c) || isAsciiLetter(c); };
}

std::function<bool(char32_t)> InputFilter::hex() {
    return [](char32_t c) { return isDigit(c) || (c >= U'a' && c <= U'f') || (c >= U'A' && c <= U'F'); };
}

std::function<bool(char32_t)> InputFilter::noWhitespace() {
    return [](char32_t c) { return !isWhiteSpace(c); };
}

std::function<bool(std::string_view)> InputFilter::decimalValidator() {
    return [](std::string_view s) {
        std::size_t i = 0;
        if (i < s.size() && s[i] == '-') ++i;
        bool separator = false;
        for (; i < s.size(); ++i) {
            const char c = s[i];
            if (c == '.' || c == ',') {
                if (separator) return false;
                separator = true;
            } else if (c < '0' || c > '9') {
                return false;
            }
        }
        return true;
    };
}

namespace detail {

std::string applyGateEdits(std::string_view span, const std::vector<GateEdit>& edits) {
    std::string out;
    std::size_t at = 0;
    for (const GateEdit& e : edits) {
        out.append(span.substr(at, e.start - at));
        out += e.text;
        at = e.end;
    }
    out.append(span.substr(at));
    return out;
}

GateResult gateEdits(const InputRules& rules, std::string_view span, std::vector<GateEdit>& edits,
                     const std::function<std::vector<std::size_t>(std::string_view)>& stops, std::size_t outside,
                     const std::function<std::string(std::string)>& whole, bool structured) {
    const bool inserts = std::any_of(edits.begin(), edits.end(), [](const GateEdit& e) { return !e.text.empty(); });
    if (!inserts || !rules.active()) return GateResult::Accepted;
    bool trimmed = false;
    if (rules.filter && !structured) {
        for (GateEdit& e : edits) {
            if (e.text.empty()) continue;
            std::string kept;
            kept.reserve(e.text.size());
            for (std::size_t i = 0; i < e.text.size();) {
                const std::size_t from = i;
                const char32_t cp = decodeUtf8(e.text, i);
                if (rules.filter(cp)) kept.append(e.text, from, i - from);
            }
            if (kept.empty()) return GateResult::Refused;  // it would only delete
            if (kept.size() != e.text.size()) {
                trimmed = true;
                e.text = std::move(kept);
            }
        }
    }
    if (rules.maxLength > 0) {
        const auto count = [&](std::string_view s) { return outside + stops(s).size() - 1; };
        const std::string candidate = applyGateEdits(span, edits);
        const std::size_t after = count(candidate);
        if (structured) {
            // Atomic: refused only when it passes the limit and grows the text.
            if (after > rules.maxLength && after > count(span)) return GateResult::Refused;
        } else if (after > rules.maxLength) {
            if (edits.size() != 1) return GateResult::Refused;
            GateEdit& e = edits.front();
            // The cuts that keep a whole cluster: the candidate's stops inside the insertion.
            std::vector<std::size_t> cuts;
            for (std::size_t b : stops(candidate))
                if (b > e.start && b < e.start + e.text.size()) cuts.push_back(b - e.start);
            const std::string full = std::move(e.text);
            const auto fits = [&](std::size_t n) {
                e.text.assign(full, 0, n);
                return count(applyGateEdits(span, edits)) <= rules.maxLength;
            };
            // The count grows with the prefix: the last cut that fits.
            std::size_t lo = 0, hi = cuts.size();  // cuts[0, lo) fit, cuts[hi, end) do not
            while (lo < hi) {
                const std::size_t mid = lo + (hi - lo) / 2;
                if (fits(cuts[mid])) lo = mid + 1;
                else hi = mid;
            }
            if (lo == 0) return GateResult::Refused;  // not one cluster fits
            e.text.assign(full, 0, cuts[lo - 1]);
            trimmed = true;
        }
    }
    if (rules.validator && !rules.validator(whole(applyGateEdits(span, edits)))) return GateResult::Refused;
    return trimmed ? GateResult::Trimmed : GateResult::Accepted;
}

}  // namespace detail

}  // namespace wb
