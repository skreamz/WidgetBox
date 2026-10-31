#include "widgetbox/code/json.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <locale>
#include <numeric>
#include <sstream>

namespace wb::code {

namespace detail {
namespace {
std::atomic<std::uint64_t> g_keyComparisons{0};
}
// Test hook: the number of key comparisons made detecting duplicate keys so far.
std::uint64_t jsonKeyComparisons() { return g_keyComparisons.load(std::memory_order_relaxed); }
}  // namespace detail

namespace {

const Json kNull;
const Json::Array kNoArray;
const Json::Object kNoObject;

// 10^0 .. 10^22: exactly representable doubles.
constexpr double kPow10[23] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
                               1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};

constexpr std::string_view kReplacement = "\xEF\xBF\xBD";

// The length (1-4) of the valid UTF-8 sequence at s[i], or 0 when the byte at i is invalid
// (overlong forms, surrogates, above U+10FFFF, truncated or stray continuation bytes).
std::size_t utf8Length(std::string_view s, std::size_t i) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    if (b0 < 0x80) return 1;
    std::size_t need;
    unsigned char lo = 0x80, hi = 0xBF;
    if (b0 >= 0xC2 && b0 <= 0xDF) {
        need = 2;
    } else if (b0 >= 0xE0 && b0 <= 0xEF) {
        need = 3;
        if (b0 == 0xE0) lo = 0xA0;
        if (b0 == 0xED) hi = 0x9F;
    } else if (b0 >= 0xF0 && b0 <= 0xF4) {
        need = 4;
        if (b0 == 0xF0) lo = 0x90;
        if (b0 == 0xF4) hi = 0x8F;
    } else {
        return 0;
    }
    if (s.size() - i < need) return 0;
    const auto b1 = static_cast<unsigned char>(s[i + 1]);
    if (b1 < lo || b1 > hi) return 0;
    for (std::size_t k = 2; k < need; ++k) {
        const auto b = static_cast<unsigned char>(s[i + k]);
        if (b < 0x80 || b > 0xBF) return 0;
    }
    return need;
}

void appendUtf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// ---------------------------------------------------------------------------------------------
// Parser

class Parser {
public:
    Parser(std::string_view text, const JsonLimits& limits)
        : s_(text), limits_(limits), maxDepth_(std::min(limits.maxDepth, kMaxJsonDepth)) {}

    bool parseDocument(Json& out) {
        if (s_.size() > limits_.maxBytes) return fail(limits_.maxBytes, "input too large");
        skipSpace();
        if (!parseValue(out, 0)) return false;
        skipSpace();
        if (pos_ != s_.size()) return fail(pos_, "unexpected data after the value");
        return true;
    }

    std::size_t errorOffset() const { return errorOffset_; }
    std::string& errorMessage() { return errorMessage_; }

private:
    bool fail(std::size_t offset, const char* message) {
        errorOffset_ = offset;
        errorMessage_ = message;
        return false;
    }

    void skipSpace() {
        while (pos_ < s_.size()) {
            const char c = s_[pos_];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
            ++pos_;
        }
    }

    bool literal(std::string_view word) {
        if (s_.substr(pos_, word.size()) != word) return false;
        pos_ += word.size();
        return true;
    }

    bool parseValue(Json& out, std::size_t depth) {
        if (++values_ > limits_.maxValues) return fail(pos_, "too many values");
        if (pos_ >= s_.size()) return fail(pos_, "unexpected end of input");
        const char c = s_[pos_];
        switch (c) {
            case '{':
                return parseObject(out, depth);
            case '[':
                return parseArray(out, depth);
            case '"': {
                std::string str;
                if (!parseString(str)) return false;
                out = Json(std::move(str));
                return true;
            }
            case 't':
                if (!literal("true")) return fail(pos_, "invalid literal");
                out = Json(true);
                return true;
            case 'f':
                if (!literal("false")) return fail(pos_, "invalid literal");
                out = Json(false);
                return true;
            case 'n':
                if (!literal("null")) return fail(pos_, "invalid literal");
                out = Json();
                return true;
            default:
                if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(out);
                return fail(pos_, "unexpected character");
        }
    }

    bool parseArray(Json& out, std::size_t depth) {
        if (depth >= maxDepth_) return fail(pos_, "nested too deeply");
        ++pos_;  // [
        Json::Array items;
        skipSpace();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            out = Json(std::move(items));
            return true;
        }
        for (;;) {
            skipSpace();
            Json item;
            if (!parseValue(item, depth + 1)) return false;
            items.push_back(std::move(item));
            skipSpace();
            if (pos_ >= s_.size()) return fail(pos_, "unterminated array");
            if (s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (s_[pos_] == ']') {
                ++pos_;
                break;
            }
            return fail(pos_, "expected ',' or ']'");
        }
        out = Json(std::move(items));
        return true;
    }

    bool parseObject(Json& out, std::size_t depth) {
        if (depth >= maxDepth_) return fail(pos_, "nested too deeply");
        ++pos_;  // {
        Json::Object members;
        skipSpace();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            out = Json(std::move(members));
            return true;
        }
        for (;;) {
            skipSpace();
            if (pos_ >= s_.size()) return fail(pos_, "unterminated object");
            if (s_[pos_] != '"') return fail(pos_, "expected a string key");
            std::string key;
            if (!parseString(key)) return false;
            skipSpace();
            if (pos_ >= s_.size() || s_[pos_] != ':') return fail(pos_, "expected ':'");
            ++pos_;
            skipSpace();
            Json value;
            if (!parseValue(value, depth + 1)) return false;
            members.emplace_back(std::move(key), std::move(value));
            skipSpace();
            if (pos_ >= s_.size()) return fail(pos_, "unterminated object");
            if (s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (s_[pos_] == '}') {
                ++pos_;
                break;
            }
            return fail(pos_, "expected ',' or '}'");
        }
        removeDuplicateKeys(members);
        out = Json(std::move(members));
        return true;
    }

    // The last value of a repeated key wins and takes the place of the first. Once per object: a
    // linear scan for few members, else a sort of the member indices by (key, index).
    static void removeDuplicateKeys(Json::Object& m) {
        const std::size_t n = m.size();
        if (n < 2) return;
        std::vector<bool> drop(n, false);
        bool any = false;
        auto merge = [&](std::size_t first, std::size_t later) {
            m[first].second = std::move(m[later].second);
            drop[later] = true;
            any = true;
        };
        if (n <= 8) {
            std::uint64_t comparisons = 0;
            for (std::size_t i = 0; i < n; ++i) {
                if (drop[i]) continue;
                for (std::size_t j = i + 1; j < n; ++j) {
                    ++comparisons;
                    if (!drop[j] && m[i].first == m[j].first) merge(i, j);
                }
            }
            detail::g_keyComparisons.fetch_add(comparisons, std::memory_order_relaxed);
        } else {
            std::vector<std::size_t> order(n);
            std::iota(order.begin(), order.end(), std::size_t{0});
            std::uint64_t comparisons = 0;
            std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
                ++comparisons;
                const int c = m[a].first.compare(m[b].first);
                return c != 0 ? c < 0 : a < b;
            });
            detail::g_keyComparisons.fetch_add(comparisons, std::memory_order_relaxed);
            std::size_t first = order[0];
            for (std::size_t i = 1; i < n; ++i) {
                if (m[order[i]].first != m[first].first) {
                    first = order[i];
                } else {
                    merge(first, order[i]);  // order is ascending by index within a key
                }
            }
        }
        if (!any) return;
        std::size_t w = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (drop[i]) continue;
            if (w != i) m[w] = std::move(m[i]);
            ++w;
        }
        m.resize(w);
    }

    static int hexValue(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    // Reads four hex digits at p (no consumption); returns false with the offset of the bad byte.
    bool hex4(std::size_t p, std::uint32_t& value, std::size_t& badAt) const {
        value = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            if (p + k >= s_.size()) {
                badAt = s_.size();
                return false;
            }
            const int h = hexValue(s_[p + k]);
            if (h < 0) {
                badAt = p + k;
                return false;
            }
            value = value * 16 + static_cast<std::uint32_t>(h);
        }
        return true;
    }

    bool parseString(std::string& out) {
        ++pos_;  // opening quote
        for (;;) {
            if (pos_ >= s_.size()) return fail(pos_, "unterminated string");
            const auto c = static_cast<unsigned char>(s_[pos_]);
            if (c == '"') {
                ++pos_;
                return true;
            }
            if (c < 0x20) return fail(pos_, "control character in string");
            if (c == '\\') {
                if (!parseEscape(out)) return false;
                continue;
            }
            if (c < 0x80) {
                out.push_back(static_cast<char>(c));
                ++pos_;
                continue;
            }
            const std::size_t len = utf8Length(s_, pos_);
            if (len == 0) {
                out.append(kReplacement);
                ++pos_;
            } else {
                out.append(s_.substr(pos_, len));
                pos_ += len;
            }
        }
    }

    bool parseEscape(std::string& out) {
        ++pos_;  // backslash
        if (pos_ >= s_.size()) return fail(pos_, "unterminated string");
        const char e = s_[pos_];
        switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                std::uint32_t cp = 0;
                std::size_t bad = 0;
                if (!hex4(pos_ + 1, cp, bad)) return fail(bad, "invalid \\u escape");
                pos_ += 5;  // u and four digits
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    std::uint32_t lowCp = 0;
                    std::size_t ignored = 0;
                    if (pos_ + 1 < s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u' &&
                        hex4(pos_ + 2, lowCp, ignored) && lowCp >= 0xDC00 && lowCp <= 0xDFFF) {
                        appendUtf8(out, 0x10000 + ((cp - 0xD800) << 10) + (lowCp - 0xDC00));
                        pos_ += 6;
                    } else {
                        out.append(kReplacement);
                    }
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    out.append(kReplacement);
                } else {
                    appendUtf8(out, cp);
                }
                return true;
            }
            default:
                return fail(pos_, "invalid escape");
        }
        ++pos_;
        return true;
    }

    bool parseNumber(Json& out) {
        const std::size_t start = pos_;
        std::size_t p = pos_;
        const bool negative = s_[p] == '-';
        if (negative) ++p;
        auto digit = [&](std::size_t i) { return i < s_.size() && s_[i] >= '0' && s_[i] <= '9'; };
        if (!digit(p)) return fail(p, "invalid number");
        const std::size_t intBegin = p;
        if (s_[p] == '0') {
            ++p;
        } else {
            while (digit(p)) ++p;
        }
        const std::size_t intEnd = p;
        std::size_t fracBegin = p, fracEnd = p;
        bool isInteger = true;
        if (p < s_.size() && s_[p] == '.') {
            ++p;
            if (!digit(p)) return fail(p, "invalid number");
            fracBegin = p;
            while (digit(p)) ++p;
            fracEnd = p;
            isInteger = false;
        }
        bool expNegative = false;
        std::size_t expBegin = p, expEnd = p;
        if (p < s_.size() && (s_[p] == 'e' || s_[p] == 'E')) {
            ++p;
            if (p < s_.size() && (s_[p] == '+' || s_[p] == '-')) {
                expNegative = s_[p] == '-';
                ++p;
            }
            if (!digit(p)) return fail(p, "invalid number");
            expBegin = p;
            while (digit(p)) ++p;
            expEnd = p;
            isInteger = false;
        }
        pos_ = p;

        if (isInteger) {
            std::int64_t v = 0;
            const char* b = s_.data() + start;
            const auto r = std::from_chars(b, s_.data() + p, v);
            if (r.ec == std::errc() && r.ptr == s_.data() + p) {
                out = Json(v);
                return true;
            }
        }

        // A decimal: up to 40 significant digits and a decimal exponent (more digits only move the
        // exponent, so a long literal costs O(length) and never reaches the stream unbounded).
        constexpr int kKeepDigits = 40;
        char kept[kKeepDigits];
        int digits = 0;
        bool truncated = false;
        std::int64_t exp10 = 0;
        auto addDigit = [&](char d) {
            if (digits == 0 && d == '0') return false;  // a leading zero is not significant
            if (digits < kKeepDigits) {
                kept[digits++] = d;
                return true;
            }
            truncated = truncated || d != '0';
            return false;
        };
        for (std::size_t i = intBegin; i < intEnd; ++i) {
            if (!addDigit(s_[i])) {
                if (digits >= kKeepDigits) ++exp10;
            }
        }
        for (std::size_t i = fracBegin; i < fracEnd; ++i) {
            if (digits >= kKeepDigits) {
                truncated = truncated || s_[i] != '0';
                continue;
            }
            addDigit(s_[i]);
            --exp10;
        }
        std::int64_t expValue = 0;
        for (std::size_t i = expBegin; i < expEnd; ++i) {
            if (expValue < 1'000'000'000) expValue = expValue * 10 + (s_[i] - '0');
        }
        exp10 += expNegative ? -expValue : expValue;

        double v = 0;
        if (digits != 0) {
            // The value is 0.d1d2...dn * 10^(digits + exp10).
            const std::int64_t magnitude = static_cast<std::int64_t>(digits) + exp10;
            if (magnitude > 310) return fail(start, "number out of range");
            if (magnitude >= -330) {
                std::uint64_t m = 0;
                if (digits <= 19) {
                    for (int i = 0; i < digits; ++i) m = m * 10 + static_cast<std::uint64_t>(kept[i] - '0');
                }
                if (digits <= 19 && m <= (std::uint64_t{1} << 53) && exp10 >= -22 && exp10 <= 22) {
                    // One correctly rounded operation on exact operands.
                    v = exp10 >= 0 ? static_cast<double>(m) * kPow10[exp10]
                                   : static_cast<double>(m) / kPow10[-exp10];
                } else {
                    // Rounded (to at most 40 significant digits) through the C++ stream in the classic locale.
                    std::string text(kept, static_cast<std::size_t>(digits));
                    if (truncated) text.push_back('1');  // sticky: only the rounding direction matters
                    text += 'e';
                    text += std::to_string(truncated ? exp10 - 1 : exp10);
                    std::istringstream in(text);
                    in.imbue(std::locale::classic());
                    in >> v;
                    // Overflow sets failbit and stores the largest double or infinity; underflow may
                    // set failbit with the right (denormal or zero) value.
                    if (in.fail() && std::fabs(v) >= std::numeric_limits<double>::max()) {
                        return fail(start, "number out of range");
                    }
                    if (std::isinf(v)) return fail(start, "number out of range");
                }
            }
        }
        out = Json(negative ? -v : v);
        return true;
    }

    std::string_view s_;
    const JsonLimits& limits_;
    std::size_t maxDepth_;
    std::size_t values_ = 0;
    std::size_t pos_ = 0;
    std::size_t errorOffset_ = 0;
    std::string errorMessage_;
};

// ---------------------------------------------------------------------------------------------
// Writer

void dumpString(std::string_view s, std::string& out) {
    static constexpr char kHex[] = "0123456789abcdef";
    out.push_back('"');
    std::size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        out += "\\u00";
                        out.push_back(kHex[c >> 4]);
                        out.push_back(kHex[c & 15]);
                    } else {
                        out.push_back(static_cast<char>(c));
                    }
            }
            ++i;
            continue;
        }
        const std::size_t len = utf8Length(s, i);
        if (len == 0) {
            out.append(kReplacement);
            ++i;
        } else {
            out.append(s.substr(i, len));
            i += len;
        }
    }
    out.push_back('"');
}

void dumpDouble(double v, std::string& out) {
    if (!std::isfinite(v)) {
        out += "null";
        return;
    }
    if (v == std::trunc(v) && std::fabs(v) < 9007199254740992.0) {
        out += std::to_string(static_cast<std::int64_t>(v));
        return;
    }
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o.precision(17);
    o << v;
    out += o.str();
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Json

Json::Json() = default;
Json::Json(std::nullptr_t) {}
Json::Json(bool value) : v_(value) {}
Json::Json(double value) : v_(value) {}
Json::Json(std::string value) : v_(std::move(value)) {}
Json::Json(std::string_view value) : v_(std::string(value)) {}
Json::Json(const char* value) : v_(std::string(value != nullptr ? value : "")) {}
Json::Json(Array value) : v_(std::move(value)) {}
Json::Json(Object value) : v_(std::move(value)) {}

Json Json::array() { return Json(Array{}); }
Json Json::object() { return Json(Object{}); }

bool Json::asBool(bool fallback) const {
    const bool* p = std::get_if<bool>(&v_);
    return p != nullptr ? *p : fallback;
}

std::int64_t Json::asInt(std::int64_t fallback) const {
    if (const auto* i = std::get_if<std::int64_t>(&v_)) return *i;
    if (const auto* d = std::get_if<double>(&v_)) {
        if (std::isfinite(*d) && *d == std::trunc(*d) && *d >= -9223372036854775808.0 &&
            *d < 9223372036854775808.0) {
            return static_cast<std::int64_t>(*d);
        }
    }
    return fallback;
}

double Json::asDouble(double fallback) const {
    if (const auto* d = std::get_if<double>(&v_)) return *d;
    if (const auto* i = std::get_if<std::int64_t>(&v_)) return static_cast<double>(*i);
    return fallback;
}

std::string_view Json::asString(std::string_view fallback) const {
    const auto* s = std::get_if<std::string>(&v_);
    return s != nullptr ? std::string_view(*s) : fallback;
}

const Json::Array& Json::asArray() const {
    const auto* a = std::get_if<Array>(&v_);
    return a != nullptr ? *a : kNoArray;
}

const Json::Object& Json::asObject() const {
    const auto* o = std::get_if<Object>(&v_);
    return o != nullptr ? *o : kNoObject;
}

const Json* Json::find(std::string_view key) const {
    const auto* o = std::get_if<Object>(&v_);
    if (o == nullptr) return nullptr;
    for (const auto& m : *o) {
        if (m.first == key) return &m.second;
    }
    return nullptr;
}

const Json& Json::operator[](std::string_view key) const {
    const Json* j = find(key);
    return j != nullptr ? *j : kNull;
}

const Json& Json::operator[](std::size_t index) const {
    const auto* a = std::get_if<Array>(&v_);
    if (a == nullptr || index >= a->size()) return kNull;
    return (*a)[index];
}

Json& Json::set(std::string key, Json value) {
    if (!std::holds_alternative<Object>(v_)) v_.emplace<Object>();
    auto& o = std::get<Object>(v_);
    for (auto& m : o) {
        if (m.first == key) {
            m.second = std::move(value);
            return *this;
        }
    }
    o.emplace_back(std::move(key), std::move(value));
    return *this;
}

Json& Json::push(Json value) {
    if (!std::holds_alternative<Array>(v_)) v_.emplace<Array>();
    std::get<Array>(v_).push_back(std::move(value));
    return *this;
}

std::size_t Json::size() const {
    if (const auto* a = std::get_if<Array>(&v_)) return a->size();
    if (const auto* o = std::get_if<Object>(&v_)) return o->size();
    return 0;
}

std::string Json::dump() const {
    std::string out;
    dumpTo(out);
    return out;
}

void Json::dumpTo(std::string& out) const {
    switch (type()) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += std::get<bool>(v_) ? "true" : "false"; break;
        case Type::Int: out += std::to_string(std::get<std::int64_t>(v_)); break;
        case Type::Double: dumpDouble(std::get<double>(v_), out); break;
        case Type::String: dumpString(std::get<std::string>(v_), out); break;
        case Type::Array: {
            out.push_back('[');
            bool first = true;
            for (const auto& v : std::get<Array>(v_)) {
                if (!first) out.push_back(',');
                first = false;
                v.dumpTo(out);
            }
            out.push_back(']');
            break;
        }
        case Type::Object: {
            out.push_back('{');
            bool first = true;
            for (const auto& m : std::get<Object>(v_)) {
                if (!first) out.push_back(',');
                first = false;
                dumpString(m.first, out);
                out.push_back(':');
                m.second.dumpTo(out);
            }
            out.push_back('}');
            break;
        }
    }
}

bool operator==(const Json& a, const Json& b) {
    const bool aNum = a.type() == Json::Type::Int || a.type() == Json::Type::Double;
    const bool bNum = b.type() == Json::Type::Int || b.type() == Json::Type::Double;
    if (aNum && bNum) {
        if (a.type() == Json::Type::Int && b.type() == Json::Type::Int) {
            return std::get<std::int64_t>(a.v_) == std::get<std::int64_t>(b.v_);
        }
        return a.asDouble() == b.asDouble();
    }
    if (a.v_.index() != b.v_.index()) return false;
    return a.v_ == b.v_;
}

std::optional<Json> parseJson(std::string_view text, JsonError* error, const JsonLimits& limits) {
    Parser parser(text, limits);
    Json value;
    if (parser.parseDocument(value)) return value;
    if (error != nullptr) {
        error->offset = parser.errorOffset();
        error->message = std::move(parser.errorMessage());
    }
    return std::nullopt;
}

}  // namespace wb::code
