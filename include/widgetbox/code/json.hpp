#pragma once
// widgetbox::code JSON: a small reader and writer for the LSP client (and any host that wants one).
// No dependency and no OS; numbers are parsed locale-independently by the module's own routine.

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace wb::code {

// A JSON value. Objects keep insertion order. Reads never throw: a missing key, a wrong type or an
// index out of range reads as a shared null (operator[]) or the given fallback.
class Json {
public:
    enum class Type : std::uint8_t { Null, Bool, Int, Double, String, Array, Object };
    using Array = std::vector<Json>;
    using Object = std::vector<std::pair<std::string, Json>>;

    Json();
    Json(std::nullptr_t);
    Json(bool value);
    // Any integral type except bool: an Int, or a Double when an unsigned value is above INT64_MAX.
    template <std::integral T>
        requires(!std::same_as<T, bool>)
    Json(T value) {
        if constexpr (std::is_unsigned_v<T>) {
            if (value > static_cast<std::uint64_t>(INT64_MAX)) {
                type_ = Type::Double;
                double_ = static_cast<double>(value);
                return;
            }
        }
        type_ = Type::Int;
        int_ = static_cast<std::int64_t>(value);
    }
    Json(double value);
    Json(std::string value);
    Json(std::string_view value);
    Json(const char* value);
    Json(Array value);
    Json(Object value);

    static Json array();
    static Json object();

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }

    bool asBool(bool fallback = false) const;
    // An Int, or a Double holding an integer within int64 range; anything else is the fallback.
    std::int64_t asInt(std::int64_t fallback = 0) const;
    // A Double, or an Int converted.
    double asDouble(double fallback = 0) const;
    // The string's bytes (valid until this value changes), or the fallback.
    std::string_view asString(std::string_view fallback = {}) const;
    // The elements (empty when this is not an array / object).
    const Array& asArray() const;
    const Object& asObject() const;

    // The member with this key (the last when a built object repeats it), else a shared null.
    const Json& operator[](std::string_view key) const;
    const Json& operator[](std::size_t index) const;
    const Json* find(std::string_view key) const;

    // Replaces the member with this key in place, else appends it. A value that is not an object
    // first becomes an empty one.
    Json& set(std::string key, Json value);
    // Appends to an array; a value that is not an array first becomes an empty one.
    Json& push(Json value);
    // The element count of an array or object, else 0.
    std::size_t size() const;

    // Compact JSON: strings escaped (invalid UTF-8 written as U+FFFD), integral numbers as
    // integers (a Double only when integral and below 2^53 in magnitude), other Doubles with 17
    // significant digits, non-finite Doubles as null. Independent of the C locale.
    std::string dump() const;
    void dumpTo(std::string& out) const;

    // Numbers compare by value across Int and Double.
    friend bool operator==(const Json& a, const Json& b);

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    std::int64_t int_ = 0;
    double double_ = 0;
    std::string string_;
    Array array_;
    Object object_;
};

struct JsonLimits {
    std::size_t maxDepth = 128;
    std::size_t maxBytes = std::size_t{64} << 20;
};

struct JsonError {
    std::size_t offset = 0;  // byte offset of the offending byte (the input's size at its end)
    std::string message;
};

// Strict RFC 8259: one value with surrounding whitespace. Trailing commas, comments, NaN, leading
// zeros and unescaped control characters are errors; so are nesting beyond limits.maxDepth and input
// beyond limits.maxBytes. \u escapes decode (a lone surrogate becomes U+FFFD) and invalid UTF-8 in
// strings becomes U+FFFD, one per invalid byte. An integer literal within int64 is an Int, any
// other number a Double (a literal beyond the double range is the error "number out of range").
// Cost is O(bytes); recursion is bounded by maxDepth.
std::optional<Json> parseJson(std::string_view text, JsonError* error = nullptr,
                              const JsonLimits& limits = {});

}  // namespace wb::code
