#include "widgetbox/code/json.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numeric>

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

// 10^0 .. 10^308 as correctly rounded doubles.
constexpr double kPow10[309] = {
    1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16,
    1e17, 1e18, 1e19, 1e20, 1e21, 1e22, 1e23, 1e24, 1e25, 1e26, 1e27, 1e28, 1e29, 1e30, 1e31, 1e32,
    1e33, 1e34, 1e35, 1e36, 1e37, 1e38, 1e39, 1e40, 1e41, 1e42, 1e43, 1e44, 1e45, 1e46, 1e47, 1e48,
    1e49, 1e50, 1e51, 1e52, 1e53, 1e54, 1e55, 1e56, 1e57, 1e58, 1e59, 1e60, 1e61, 1e62, 1e63, 1e64,
    1e65, 1e66, 1e67, 1e68, 1e69, 1e70, 1e71, 1e72, 1e73, 1e74, 1e75, 1e76, 1e77, 1e78, 1e79, 1e80,
    1e81, 1e82, 1e83, 1e84, 1e85, 1e86, 1e87, 1e88, 1e89, 1e90, 1e91, 1e92, 1e93, 1e94, 1e95, 1e96,
    1e97, 1e98, 1e99, 1e100, 1e101, 1e102, 1e103, 1e104, 1e105, 1e106, 1e107, 1e108, 1e109, 1e110,
    1e111, 1e112, 1e113, 1e114, 1e115, 1e116, 1e117, 1e118, 1e119, 1e120, 1e121, 1e122, 1e123,
    1e124, 1e125, 1e126, 1e127, 1e128, 1e129, 1e130, 1e131, 1e132, 1e133, 1e134, 1e135, 1e136,
    1e137, 1e138, 1e139, 1e140, 1e141, 1e142, 1e143, 1e144, 1e145, 1e146, 1e147, 1e148, 1e149,
    1e150, 1e151, 1e152, 1e153, 1e154, 1e155, 1e156, 1e157, 1e158, 1e159, 1e160, 1e161, 1e162,
    1e163, 1e164, 1e165, 1e166, 1e167, 1e168, 1e169, 1e170, 1e171, 1e172, 1e173, 1e174, 1e175,
    1e176, 1e177, 1e178, 1e179, 1e180, 1e181, 1e182, 1e183, 1e184, 1e185, 1e186, 1e187, 1e188,
    1e189, 1e190, 1e191, 1e192, 1e193, 1e194, 1e195, 1e196, 1e197, 1e198, 1e199, 1e200, 1e201,
    1e202, 1e203, 1e204, 1e205, 1e206, 1e207, 1e208, 1e209, 1e210, 1e211, 1e212, 1e213, 1e214,
    1e215, 1e216, 1e217, 1e218, 1e219, 1e220, 1e221, 1e222, 1e223, 1e224, 1e225, 1e226, 1e227,
    1e228, 1e229, 1e230, 1e231, 1e232, 1e233, 1e234, 1e235, 1e236, 1e237, 1e238, 1e239, 1e240,
    1e241, 1e242, 1e243, 1e244, 1e245, 1e246, 1e247, 1e248, 1e249, 1e250, 1e251, 1e252, 1e253,
    1e254, 1e255, 1e256, 1e257, 1e258, 1e259, 1e260, 1e261, 1e262, 1e263, 1e264, 1e265, 1e266,
    1e267, 1e268, 1e269, 1e270, 1e271, 1e272, 1e273, 1e274, 1e275, 1e276, 1e277, 1e278, 1e279,
    1e280, 1e281, 1e282, 1e283, 1e284, 1e285, 1e286, 1e287, 1e288, 1e289, 1e290, 1e291, 1e292,
    1e293, 1e294, 1e295, 1e296, 1e297, 1e298, 1e299, 1e300, 1e301, 1e302, 1e303, 1e304, 1e305,
    1e306, 1e307, 1e308,
};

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
    Parser(std::string_view text, const JsonLimits& limits) : s_(text), limits_(limits) {}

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
        if (depth >= limits_.maxDepth) return fail(pos_, "nested too deeply");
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
        if (depth >= limits_.maxDepth) return fail(pos_, "nested too deeply");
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
            for (std::size_t i = 0; i < n; ++i) {
                if (drop[i]) continue;
                for (std::size_t j = i + 1; j < n; ++j) {
                    detail::g_keyComparisons.fetch_add(1, std::memory_order_relaxed);
                    if (!drop[j] && m[i].first == m[j].first) merge(i, j);
                }
            }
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

        // Own decimal routine: up to 19 significant digits, the rest only moves the exponent.
        std::uint64_t mantissa = 0;
        int digits = 0;
        std::int64_t exp10 = 0;
        for (std::size_t i = intBegin; i < intEnd; ++i) {
            const int d = s_[i] - '0';
            if (digits < 19) {
                if (digits > 0 || d != 0) {
                    mantissa = mantissa * 10 + static_cast<std::uint64_t>(d);
                    ++digits;
                }
            } else {
                ++exp10;
            }
        }
        for (std::size_t i = fracBegin; i < fracEnd; ++i) {
            const int d = s_[i] - '0';
            if (digits < 19) {
                if (digits > 0 || d != 0) {
                    mantissa = mantissa * 10 + static_cast<std::uint64_t>(d);
                    ++digits;
                }
                --exp10;
            }
        }
        std::int64_t expValue = 0;
        for (std::size_t i = expBegin; i < expEnd; ++i) {
            if (expValue < 1'000'000'000) expValue = expValue * 10 + (s_[i] - '0');
        }
        exp10 += expNegative ? -expValue : expValue;

        double v = 0;
        if (mantissa != 0) {
            if (exp10 > 400) return fail(start, "number out of range");
            if (exp10 >= -400) v = scale(static_cast<double>(mantissa), exp10);
            if (std::isinf(v)) return fail(start, "number out of range");
        }
        out = Json(negative ? -v : v);
        return true;
    }

    static double scale(double m, std::int64_t e) {
        if (e >= 0) {
            if (e <= 308) return m * kPow10[e];
            return (m * kPow10[308]) * kPow10[e - 308];
        }
        const std::int64_t n = -e;
        if (n <= 308) return m / kPow10[n];
        return (m / kPow10[308]) / kPow10[n - 308];
    }

    std::string_view s_;
    const JsonLimits& limits_;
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
    char buf[40];
    const int n = std::snprintf(buf, sizeof buf, "%.17g", v);
    for (int i = 0; i < n && i < static_cast<int>(sizeof buf); ++i) {
        out.push_back(buf[i] == ',' ? '.' : buf[i]);
    }
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Json

Json::Json() = default;
Json::Json(std::nullptr_t) {}
Json::Json(bool value) : type_(Type::Bool), bool_(value) {}
Json::Json(double value) : type_(Type::Double), double_(value) {}
Json::Json(std::string value) : type_(Type::String), string_(std::move(value)) {}
Json::Json(std::string_view value) : type_(Type::String), string_(value) {}
Json::Json(const char* value) : type_(Type::String), string_(value != nullptr ? value : "") {}
Json::Json(Array value) : type_(Type::Array), array_(std::move(value)) {}
Json::Json(Object value) : type_(Type::Object), object_(std::move(value)) {}

Json Json::array() { return Json(Array{}); }
Json Json::object() { return Json(Object{}); }

bool Json::asBool(bool fallback) const { return type_ == Type::Bool ? bool_ : fallback; }

std::int64_t Json::asInt(std::int64_t fallback) const {
    if (type_ == Type::Int) return int_;
    if (type_ == Type::Double && std::isfinite(double_) && double_ == std::trunc(double_) &&
        double_ >= -9223372036854775808.0 && double_ < 9223372036854775808.0) {
        return static_cast<std::int64_t>(double_);
    }
    return fallback;
}

double Json::asDouble(double fallback) const {
    if (type_ == Type::Double) return double_;
    if (type_ == Type::Int) return static_cast<double>(int_);
    return fallback;
}

std::string_view Json::asString(std::string_view fallback) const {
    return type_ == Type::String ? std::string_view(string_) : fallback;
}

const Json::Array& Json::asArray() const { return type_ == Type::Array ? array_ : kNoArray; }
const Json::Object& Json::asObject() const { return type_ == Type::Object ? object_ : kNoObject; }

const Json* Json::find(std::string_view key) const {
    if (type_ != Type::Object) return nullptr;
    for (const auto& m : object_) {
        if (m.first == key) return &m.second;
    }
    return nullptr;
}

const Json& Json::operator[](std::string_view key) const {
    const Json* j = find(key);
    return j != nullptr ? *j : kNull;
}

const Json& Json::operator[](std::size_t index) const {
    if (type_ != Type::Array || index >= array_.size()) return kNull;
    return array_[index];
}

Json& Json::set(std::string key, Json value) {
    if (type_ != Type::Object) *this = Json::object();
    for (auto& m : object_) {
        if (m.first == key) {
            m.second = std::move(value);
            return *this;
        }
    }
    object_.emplace_back(std::move(key), std::move(value));
    return *this;
}

Json& Json::push(Json value) {
    if (type_ != Type::Array) *this = Json::array();
    array_.push_back(std::move(value));
    return *this;
}

std::size_t Json::size() const {
    if (type_ == Type::Array) return array_.size();
    if (type_ == Type::Object) return object_.size();
    return 0;
}

std::string Json::dump() const {
    std::string out;
    dumpTo(out);
    return out;
}

void Json::dumpTo(std::string& out) const {
    switch (type_) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += bool_ ? "true" : "false"; break;
        case Type::Int: out += std::to_string(int_); break;
        case Type::Double: dumpDouble(double_, out); break;
        case Type::String: dumpString(string_, out); break;
        case Type::Array: {
            out.push_back('[');
            bool first = true;
            for (const auto& v : array_) {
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
            for (const auto& m : object_) {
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
    const bool aNum = a.type_ == Json::Type::Int || a.type_ == Json::Type::Double;
    const bool bNum = b.type_ == Json::Type::Int || b.type_ == Json::Type::Double;
    if (aNum && bNum) {
        if (a.type_ == Json::Type::Int && b.type_ == Json::Type::Int) return a.int_ == b.int_;
        return a.asDouble() == b.asDouble();
    }
    if (a.type_ != b.type_) return false;
    switch (a.type_) {
        case Json::Type::Null: return true;
        case Json::Type::Bool: return a.bool_ == b.bool_;
        case Json::Type::String: return a.string_ == b.string_;
        case Json::Type::Array: return a.array_ == b.array_;
        case Json::Type::Object: return a.object_ == b.object_;
        default: return false;
    }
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
