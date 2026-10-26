// The property model (include/widgetbox/property.hpp): names, text forms and value equality.
#include <doctest/doctest.h>

#include <any>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

#include "widgetbox/property.hpp"

namespace {

using wb::ColorF;
using wb::EnumItem;
using wb::PropertyCustom;
using wb::PropertyDesc;
using wb::PropertyType;
using wb::PropertyValue;
using wb::PropertyVector;

PropertyDesc desc(PropertyType type) {
    PropertyDesc d;
    d.id = "value";
    d.type = type;
    return d;
}

PropertyDesc enumDesc(PropertyType type) {
    PropertyDesc d = desc(type);
    d.meta.enumItems = {{"Static", 1}, {"Occluder", 2}, {"Trigger", 4}};
    return d;
}

PropertyVector vec(std::initializer_list<double> v) {
    PropertyVector out;
    for (double x : v) out.v[out.size++] = x;
    return out;
}

// The Int alternative of a parsed value, or -1.
std::int64_t intOf(const std::optional<PropertyValue>& v) {
    const std::int64_t* i = v ? std::get_if<std::int64_t>(&*v) : nullptr;
    return i ? *i : -1;
}

// Text of v, parsed back: the parsed value must equal v.
void checkRoundTrip(const PropertyDesc& d, const PropertyValue& v, const std::string& text) {
    CHECK(wb::propertyValueToText(d, v) == text);
    const std::optional<PropertyValue> back = wb::propertyValueFromText(d, text);
    REQUIRE(back.has_value());
    CHECK(wb::propertyValuesEqual(d, *back, v));
}

}  // namespace

TEST_CASE("nicifyPropertyName splits camel and snake case and drops m_") {
    CHECK(wb::nicifyPropertyName("castShadows") == "Cast Shadows");
    CHECK(wb::nicifyPropertyName("m_cast_shadows") == "Cast Shadows");
    CHECK(wb::nicifyPropertyName("HDRColor") == "HDR Color");
    CHECK(wb::nicifyPropertyName("x") == "X");
    CHECK(wb::nicifyPropertyName("position2D") == "Position 2D");
    CHECK(wb::nicifyPropertyName("max_HP") == "Max HP");
    CHECK(wb::nicifyPropertyName("") == "");
}

TEST_CASE("text forms round-trip every built-in type") {
    checkRoundTrip(desc(PropertyType::Bool), true, "true");
    checkRoundTrip(desc(PropertyType::Bool), false, "false");
    checkRoundTrip(desc(PropertyType::Int), std::int64_t{-42}, "-42");
    checkRoundTrip(desc(PropertyType::Float), 0.1, "0.1");
    checkRoundTrip(desc(PropertyType::Float), -2.5, "-2.5");
    checkRoundTrip(desc(PropertyType::String), std::string("a name with spaces"), "a name with spaces");
    checkRoundTrip(enumDesc(PropertyType::Enum), std::int64_t{2}, "Occluder");
    checkRoundTrip(enumDesc(PropertyType::Flags), std::int64_t{3}, "Static|Occluder");
    checkRoundTrip(enumDesc(PropertyType::Flags), std::int64_t{0}, "0");

    const ColorF c{0x33 / 255.f, 0x66 / 255.f, 0x99 / 255.f, 0xCC / 255.f};
    checkRoundTrip(desc(PropertyType::Color), c, "#336699CC");
    PropertyDesc opaque = desc(PropertyType::Color);
    opaque.meta.alpha = false;
    checkRoundTrip(opaque, ColorF{c.r, c.g, c.b, 1}, "#336699");

    PropertyDesc hdr = desc(PropertyType::Color);
    hdr.meta.hdr = true;
    checkRoundTrip(hdr, ColorF{4, 2, 1, 1}, "(4.0000, 2.0000, 1.0000, 1.0000)");

    checkRoundTrip(desc(PropertyType::Vector), vec({1, 2.5, -3}), "(1, 2.5, -3)");
    checkRoundTrip(desc(PropertyType::Path), std::string("/home/me/a file.png"), "/home/me/a file.png");
}

TEST_CASE("text forms of non-text types and wrong alternatives are empty") {
    CHECK(wb::propertyValueToText(desc(PropertyType::Object), PropertyValue{}) == "");
    CHECK(wb::propertyValueToText(desc(PropertyType::Array), PropertyValue{}) == "");
    CHECK(wb::propertyValueToText(desc(PropertyType::Custom), PropertyCustom{std::any(1)}) == "");
    CHECK(wb::propertyValueToText(desc(PropertyType::Int), std::string("5")) == "");
}

TEST_CASE("Paste refuses text of the wrong form") {
    using wb::propertyValueFromText;
    CHECK_FALSE(propertyValueFromText(desc(PropertyType::Bool), "maybe"));
    CHECK_FALSE(propertyValueFromText(desc(PropertyType::Int), "1.5"));
    CHECK_FALSE(propertyValueFromText(desc(PropertyType::Int), "1e300"));
    CHECK_FALSE(propertyValueFromText(desc(PropertyType::Float), "abc"));
    CHECK_FALSE(propertyValueFromText(desc(PropertyType::Color), "#12"));
    CHECK_FALSE(propertyValueFromText(desc(PropertyType::Vector), "(1)"));
    CHECK_FALSE(propertyValueFromText(desc(PropertyType::Vector), "(1, 2, 3, 4, 5)"));
    CHECK_FALSE(propertyValueFromText(desc(PropertyType::Vector), "(1, 2"));
    // The count comes from the text (the grid refuses one that differs from the row's value).
    const std::optional<PropertyValue> two = propertyValueFromText(desc(PropertyType::Vector), "1, 2");
    REQUIRE(two);
    CHECK(std::get<PropertyVector>(*two).size == 2);
    CHECK_FALSE(propertyValueFromText(enumDesc(PropertyType::Enum), "Moving"));
    CHECK_FALSE(propertyValueFromText(enumDesc(PropertyType::Flags), "Static|"));
    CHECK_FALSE(propertyValueFromText(desc(PropertyType::Object), "anything"));
    CHECK_FALSE(propertyValueFromText(desc(PropertyType::Array), "anything"));
    CHECK_FALSE(propertyValueFromText(desc(PropertyType::Custom), "anything"));
    CHECK_FALSE(propertyValueFromText(desc(PropertyType::Custom), ""));

    PropertyDesc hdr = desc(PropertyType::Color);
    hdr.meta.hdr = true;
    CHECK_FALSE(propertyValueFromText(hdr, "(1, -1, 1, 1)"));
    CHECK_FALSE(propertyValueFromText(hdr, "(1, 1, 1, 2)"));
    // An HDR field also takes the hex form, and either decimal form.
    const std::optional<PropertyValue> hex = propertyValueFromText(hdr, "#FF0000");
    REQUIRE(hex);
    CHECK(std::get<ColorF>(*hex) == ColorF{1, 0, 0, 1});
    const std::optional<PropertyValue> trimmed = propertyValueFromText(hdr, "(4, 2, 1, 0.5)");
    REQUIRE(trimmed);
    CHECK(std::get<ColorF>(*trimmed) == ColorF{4, 2, 1, 0.5f});
}

TEST_CASE("Enum Paste accepts a name or a number and Flags Paste accepts names joined by bars") {
    using wb::propertyValueFromText;
    const PropertyDesc e = enumDesc(PropertyType::Enum);
    CHECK(intOf(propertyValueFromText(e, "Trigger")) == 4);
    CHECK(intOf(propertyValueFromText(e, " Trigger ")) == 4);
    CHECK(intOf(propertyValueFromText(e, "2")) == 2);
    // A number no item has is refused, though it still shows as its number.
    CHECK_FALSE(propertyValueFromText(e, "7"));
    CHECK_FALSE(propertyValueFromText(e, "3"));
    CHECK(wb::propertyValueToText(e, std::int64_t{7}) == "7");

    const PropertyDesc f = enumDesc(PropertyType::Flags);
    CHECK(intOf(propertyValueFromText(f, "Static|Trigger")) == 5);
    CHECK(intOf(propertyValueFromText(f, "Trigger | Occluder")) == 6);
    CHECK(intOf(propertyValueFromText(f, "Static|8")) == 9);
    CHECK(intOf(propertyValueFromText(f, "0")) == 0);
    // Bits no item names show as a number after the names.
    CHECK(wb::propertyValueToText(f, std::int64_t{9}) == "Static|8");
}

TEST_CASE("propertyValuesEqual treats NaN as equal and compares Custom values only through equals") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const PropertyDesc f = desc(PropertyType::Float);
    CHECK(wb::propertyValuesEqual(f, nan, nan));
    CHECK_FALSE(wb::propertyValuesEqual(f, nan, 1.0));
    CHECK(wb::propertyValuesEqual(f, 1.0, 1.0));
    CHECK_FALSE(wb::propertyValuesEqual(f, 1.0, std::int64_t{1}));

    const PropertyDesc v = desc(PropertyType::Vector);
    CHECK(wb::propertyValuesEqual(v, vec({nan, 2}), vec({nan, 2})));
    CHECK_FALSE(wb::propertyValuesEqual(v, vec({1, 2}), vec({1, 2, 0})));
    CHECK_FALSE(wb::propertyValuesEqual(v, vec({1, 2}), vec({1, 3})));

    PropertyDesc c = desc(PropertyType::Custom);
    const PropertyValue a = PropertyCustom{std::any(1)}, b = PropertyCustom{std::any(1)};
    CHECK_FALSE(wb::propertyValuesEqual(c, a, b));
    c.meta.equals = [](const std::any& x, const std::any& y) {
        return std::any_cast<int>(x) == std::any_cast<int>(y);
    };
    CHECK(wb::propertyValuesEqual(c, a, b));
    CHECK_FALSE(wb::propertyValuesEqual(c, a, PropertyCustom{std::any(2)}));
}

TEST_CASE("a PropertyValue built from an int literal is an Int") {
    const PropertyValue i = 5;
    CHECK(std::holds_alternative<std::int64_t>(i));
    const PropertyValue s = "x";
    CHECK(std::holds_alternative<std::string>(s));
    const PropertyValue f = 2.5f;
    CHECK(std::holds_alternative<double>(f));
    const PropertyValue b = true;
    CHECK(std::holds_alternative<bool>(b));
    // Types that would silently lose their meaning do not convert at all.
    static_assert(!std::is_constructible_v<PropertyValue, std::size_t>);
    static_assert(!std::is_constructible_v<PropertyValue, std::uint64_t>);
    static_assert(!std::is_constructible_v<PropertyValue, std::string_view>);
    static_assert(!std::is_convertible_v<std::size_t, PropertyValue>);
}

TEST_CASE("nicifyPropertyName handles digits, underscores and other bytes") {
    CHECK(wb::nicifyPropertyName("vec3Length") == "Vec 3 Length");
    CHECK(wb::nicifyPropertyName("x1y2") == "X 1y 2");
    CHECK(wb::nicifyPropertyName("position2D") == "Position 2D");
    CHECK(wb::nicifyPropertyName("__lod__bias__") == "Lod Bias");
    CHECK(wb::nicifyPropertyName("_private") == "Private");
    // Non-ASCII bytes stay inside their word, unchanged.
    CHECK(wb::nicifyPropertyName("caf\xC3\xA9Name") == "Caf\xC3\xA9Name");
    // An id that names no word is its own label.
    CHECK(wb::nicifyPropertyName("m_") == "m_");
    CHECK(wb::nicifyPropertyName("_") == "_");
}

TEST_CASE("Int and Flags text is exact over the whole int64 range") {
    using wb::propertyValueFromText;
    const PropertyDesc i = desc(PropertyType::Int);
    checkRoundTrip(i, std::numeric_limits<std::int64_t>::min(), "-9223372036854775808");
    checkRoundTrip(i, std::numeric_limits<std::int64_t>::max(), "9223372036854775807");
    CHECK(intOf(propertyValueFromText(i, "9007199254740993")) == 9007199254740993);
    CHECK(intOf(propertyValueFromText(i, "+12")) == 12);
    CHECK_FALSE(propertyValueFromText(i, "9223372036854775808"));
    CHECK_FALSE(propertyValueFromText(i, "-9223372036854775809"));
    CHECK_FALSE(propertyValueFromText(i, "1,000"));
    CHECK_FALSE(propertyValueFromText(i, "1.5"));
    CHECK_FALSE(propertyValueFromText(i, "1e3"));
    CHECK_FALSE(propertyValueFromText(i, "-"));

    const PropertyDesc f = enumDesc(PropertyType::Flags);
    checkRoundTrip(f, std::int64_t{-8} | 3, "Static|Occluder|-8");
    checkRoundTrip(f, std::numeric_limits<std::int64_t>::min(), "-9223372036854775808");
}

TEST_CASE("Float text covers NaN and the infinities") {
    using wb::propertyValueFromText;
    const PropertyDesc f = desc(PropertyType::Float);
    const double inf = std::numeric_limits<double>::infinity();
    checkRoundTrip(f, std::numeric_limits<double>::quiet_NaN(), "nan");
    checkRoundTrip(f, inf, "inf");
    checkRoundTrip(f, -inf, "-inf");
    const std::optional<PropertyValue> upper = propertyValueFromText(f, "INF");
    REQUIRE(upper);
    CHECK(std::get<double>(*upper) == inf);
    const std::optional<PropertyValue> nan = propertyValueFromText(f, " NaN ");
    REQUIRE(nan);
    CHECK(std::isnan(std::get<double>(*nan)));
    CHECK_FALSE(propertyValueFromText(f, "infinity"));
}

TEST_CASE("Paste ignores line ends around the text") {
    using wb::propertyValueFromText;
    CHECK(propertyValueFromText(desc(PropertyType::Bool), "true\n"));
    CHECK(intOf(propertyValueFromText(desc(PropertyType::Int), " 5\r\n")) == 5);
    CHECK(propertyValueFromText(desc(PropertyType::Vector), "(1, 2)\n"));
    CHECK(intOf(propertyValueFromText(enumDesc(PropertyType::Flags), "Static | Occluder\r\n")) == 3);
}

TEST_CASE("HDR colour text without alpha has three components") {
    PropertyDesc hdr = desc(PropertyType::Color);
    hdr.meta.hdr = true;
    hdr.meta.alpha = false;
    checkRoundTrip(hdr, ColorF{4, 2, 0.5f, 1}, "(4.0000, 2.0000, 0.5000)");
    const std::optional<PropertyValue> four = wb::propertyValueFromText(hdr, "(4, 2, 1, 0.5)");
    REQUIRE(four);
    CHECK(std::get<ColorF>(*four) == ColorF{4, 2, 1, 1});
}
