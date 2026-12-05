#pragma once
/// @file
/// widgetbox::code JSON: a small reader and writer for the LSP client (and any host that wants one).
/// No dependency and no OS; numbers are parsed locale-independently by the module's own routine.

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace wb::code {

/// @addtogroup editor
/// @{

/// A JSON value. Objects keep insertion order. Reads never throw: a missing key, a wrong type or an
/// index out of range reads as a shared null (operator[]) or the given fallback.
class Json {
public:
    enum class Type : std::uint8_t { Null, Bool, Int, Double, String, Array, Object };
    using Array = std::vector<Json>;
    using Object = std::vector<std::pair<std::string, Json>>;

    Json();
    Json(std::nullptr_t);
    Json(bool value);
    /// Any integral type except bool: an Int, or a Double when an unsigned value is above INT64_MAX.
    /// Note that char types are integral too: Json('x') is the Int 120, not a string.
    template <std::integral T>
        requires(!std::same_as<T, bool>)
    Json(T value) {
        if constexpr (std::is_unsigned_v<T>) {
            if (value > static_cast<std::uint64_t>(INT64_MAX)) {
                v_.template emplace<double>(static_cast<double>(value));
                return;
            }
        }
        v_.template emplace<std::int64_t>(static_cast<std::int64_t>(value));
    }
    Json(double value);
    Json(std::string value);
    Json(std::string_view value);
    Json(const char* value);
    Json(Array value);
    Json(Object value);

    static Json array();
    static Json object();

    Type type() const { return static_cast<Type>(v_.index()); }
    bool isNull() const { return v_.index() == 0; }

    bool asBool(bool fallback = false) const;
    /// An Int, or a Double holding an integer within int64 range; anything else is the fallback.
    std::int64_t asInt(std::int64_t fallback = 0) const;
    /// A Double, or an Int converted.
    double asDouble(double fallback = 0) const;
    /// The string's bytes (valid until this value changes), or the fallback.
    std::string_view asString(std::string_view fallback = {}) const;
    /// The elements (empty when this is not an array / object).
    const Array& asArray() const;
    const Object& asObject() const;

    /// The member with this key (the last when a built object repeats it), else a shared null.
    const Json& operator[](std::string_view key) const;
    const Json& operator[](std::size_t index) const;
    const Json* find(std::string_view key) const;

    /// Replaces the member with this key in place, else appends it. A value that is not an object
    /// first becomes an empty one.
    Json& set(std::string key, Json value);
    /// Appends to an array; a value that is not an array first becomes an empty one.
    Json& push(Json value);
    /// The element count of an array or object, else 0.
    std::size_t size() const;

    /// Compact JSON: strings escaped (invalid UTF-8 written as U+FFFD), integral numbers as
    /// integers (a Double only when integral and below 2^53 in magnitude, so -0.0 is written 0 and
    /// reads back as the Int 0), other Doubles with 17 significant digits (parse(dump(x)) is x
    /// exactly), non-finite Doubles as null (they never round-trip). Independent of the C locale.
    std::string dump() const;
    void dumpTo(std::string& out) const;

    // Numbers compare by value across Int and Double (through double, so 2^53 + 1 equals 2^53.0);
    // objects compare member by member in order ({"a":1,"b":2} differs from {"b":2,"a":1}); a NaN
    // Double equals nothing, itself included (a parsed value never holds one).
    friend bool operator==(const Json& a, const Json& b);

private:
    /// The alternatives are in Type order, so type() is the index.
    std::variant<std::monostate, bool, std::int64_t, double, std::string, Array, Object> v_;
};

/// The deepest nesting parseJson will ever accept, whatever JsonLimits::maxDepth says: recursion
/// (parsing, dump and destruction) uses a few hundred bytes of stack per level.
inline constexpr std::size_t kMaxJsonDepth = 512;

/// Caps on what parseJson accepts.
struct JsonLimits {
    std::size_t maxDepth = 128;                    ///< clamped to kMaxJsonDepth
    std::size_t maxBytes = std::size_t{64} << 20;  ///< input beyond this is an error
    std::size_t maxValues = 2'000'000;             ///< values parsed (every element and member)
};

/// Where and why parseJson failed.
struct JsonError {
    std::size_t offset = 0;  ///< byte offset of the offending byte (the input's size at its end)
    std::string message;
};

/// Strict RFC 8259: one value with surrounding whitespace. Trailing commas, comments, NaN, leading
/// zeros and unescaped control characters are errors; so are nesting beyond limits.maxDepth (at most
/// kMaxJsonDepth), input beyond limits.maxBytes and more than limits.maxValues values ("too many
/// values"; a value costs about 40 bytes plus its container's growth). `\u` escapes decode (a lone
/// surrogate becomes U+FFFD) and invalid UTF-8 in strings becomes U+FFFD, one per invalid byte. An
/// integer literal within int64 is an Int, any other number a Double, correctly rounded except for
/// literals over 40 significant digits within about 1e-40 of a halfway point, which may be 1 ulp
/// off (a literal beyond the double range is the error "number out of range").
/// Cost is O(bytes); recursion is bounded by maxDepth.
std::optional<Json> parseJson(std::string_view text, JsonError* error = nullptr,
                              const JsonLimits& limits = {});

/// @}

}  // namespace wb::code
