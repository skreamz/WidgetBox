#include <doctest/doctest.h>

#include <clocale>
#include <cstdio>
#include <cstring>
#include <random>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

#include "widgetbox/code/json.hpp"

namespace wb::code::detail {
std::uint64_t jsonKeyComparisons();
}

// JSON: the reader's strict grammar and hostile-input bounds, and the writer.

namespace {

using wb::code::Json;
using wb::code::JsonError;
using wb::code::JsonLimits;
using wb::code::parseJson;

std::optional<Json> parse(std::string_view text, JsonError* e = nullptr) { return parseJson(text, e); }

// Parses `text`, expecting failure at `offset`.
void expectError(std::string_view text, std::size_t offset) {
    JsonError e;
    e.offset = 9999;
    CHECK_MESSAGE(!parse(text, &e).has_value(), text);
    CHECK_MESSAGE(e.offset == offset, text);
    CHECK_MESSAGE(!e.message.empty(), text);
}

// The six characters of a \uXXXX escape.
std::string uesc(unsigned cp) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "%cu%04x", 92, cp);
    return buf;
}

std::string str(std::string_view text) {
    auto j = parse(text);
    REQUIRE(j.has_value());
    return std::string(j->asString());
}

}  // namespace

TEST_CASE("parse and dump round-trip an LSP message") {
    const std::string text =
        R"({"jsonrpc":"2.0","id":7,"method":"textDocument/hover","params":{"position":{"line":3,"character":12}}})";
    auto j = parse(text);
    REQUIRE(j.has_value());
    CHECK((*j)["params"]["position"]["character"].asInt() == 12);
    CHECK((*j)["method"].asString() == "textDocument/hover");
    CHECK(j->dump() == text);
}

TEST_CASE("missing keys and wrong types read as null or the fallback") {
    auto j = parse(R"({"id":7,"list":[1,2]})");
    REQUIRE(j.has_value());
    CHECK((*j)["nope"]["deeper"].isNull());
    CHECK((*j)["id"].asString("x") == "x");
    CHECK((*j)[99].isNull());
    CHECK((*j)["list"][5].isNull());
    CHECK((*j)["list"][1].asInt() == 2);
    CHECK((*j)["list"].size() == 2);
    CHECK((*j)["id"].asBool(true));
    CHECK((*j)["id"].asArray().empty());
    CHECK((*j)["list"].asObject().empty());
    CHECK(j->find("id") != nullptr);
    CHECK(j->find("zz") == nullptr);
}

TEST_CASE("numbers: int64 edges, fractions and exponents") {
    auto a = parse("9223372036854775807");
    REQUIRE(a.has_value());
    CHECK(a->type() == Json::Type::Int);
    CHECK(a->asInt() == INT64_MAX);
    auto b = parse("9223372036854775808");
    REQUIRE(b.has_value());
    CHECK(b->type() == Json::Type::Double);
    auto c = parse("-0");
    REQUIRE(c.has_value());
    CHECK(c->type() == Json::Type::Int);
    CHECK(c->asInt(5) == 0);
    auto d = parse("1.5e3");
    REQUIRE(d.has_value());
    CHECK(d->type() == Json::Type::Double);
    CHECK(d->asDouble() == 1500.0);
    CHECK(d->asInt() == 1500);
    JsonError e;
    CHECK(!parse("1e400", &e).has_value());
    CHECK(e.message == "number out of range");
    auto f = parse(Json(0.1).dump());
    REQUIRE(f.has_value());
    CHECK(std::fabs(f->asDouble() - 0.1) < 1e-15);
    CHECK(Json(2.0).dump() == "2");
    CHECK(Json(1.5).dump() == "1.5");
    CHECK(Json(-3).asDouble() == -3.0);
    CHECK(Json(2.5).asInt(7) == 7);
}

TEST_CASE("number edge cases") {
    auto m = parse("-9223372036854775808");
    REQUIRE(m.has_value());
    CHECK(m->type() == Json::Type::Int);
    CHECK(m->asInt() == INT64_MIN);
    expectError("-", 1);
    expectError("1.", 2);
    expectError(".5", 0);
    expectError("+1", 0);
    expectError("1e", 2);
    expectError("-01", 2);
    auto up = parse("1E+2");
    REQUIRE(up.has_value());
    CHECK(up->type() == Json::Type::Double);
    CHECK(up->asDouble() == 100.0);
    auto tiny = parse("1e-400");
    REQUIRE(tiny.has_value());
    CHECK(tiny->type() == Json::Type::Double);
    CHECK(tiny->asDouble() == 0.0);
    JsonError e;
    CHECK(!parse("1e99999999999999999999", &e).has_value());
    CHECK(e.message == "number out of range");
    auto zero = parse("1e-99999999999999999999");
    REQUIRE(zero.has_value());
    CHECK(zero->asDouble() == 0.0);
    CHECK(!parse(std::string(10000, '9'), &e).has_value());
    CHECK(e.message == "number out of range");
    auto frac = parse("0." + std::string(10000, '0') + "1");
    REQUIRE(frac.has_value());
    CHECK(frac->type() == Json::Type::Double);
    CHECK(frac->asDouble() == 0.0);
    auto longFrac = parse("1." + std::string(10000, '0') + "1");
    REQUIRE(longFrac.has_value());
    CHECK(longFrac->asDouble() == 1.0);
    auto neg = parse("-2.5");
    REQUIRE(neg.has_value());
    CHECK(neg->asDouble() == -2.5);
    CHECK(Json(5).type() == Json::Type::Int);
    CHECK(Json(std::size_t{5}).asInt() == 5);
    CHECK(Json(5LL).asInt() == 5);
    CHECK(Json(5u).asInt() == 5);
    CHECK(Json(std::size_t{5}).type() == Json::Type::Int);
    CHECK(Json(std::uint64_t{1} << 63).type() == Json::Type::Double);
    CHECK(Json(true).type() == Json::Type::Bool);
}

TEST_CASE("escapes and surrogate pairs decode to UTF-8") {
    // Escapes are built at run time so the source never holds a decodable backslash-u sequence.
    CHECK(str("\"" + uesc(0xD83D) + uesc(0xDE00) + "\"") == "\xF0\x9F\x98\x80");
    CHECK(str("\"" + uesc(0xD83D) + uesc(0xDC4D) + "\"") == "\xF0\x9F\x91\x8D");
    CHECK(str("\"" + uesc(0xD800) + "\"") == "\xEF\xBF\xBD");
    CHECK(str("\"" + uesc(0x41) + "\\n\"") == "A\n");
    CHECK(str("\"" + uesc(0xE9) + "\"") == "\xC3\xA9");              // two bytes
    CHECK(str("\"" + uesc(0x20AC) + "\"") == "\xE2\x82\xAC");          // three bytes
    CHECK(str("\"" + uesc(0x7FF) + uesc(0x800) + uesc(0xFFFF) + "\"") ==
          "\xDF\xBF\xE0\xA0\x80\xEF\xBF\xBF");                      // the length boundaries
    CHECK(str("\"" + uesc(0xDBFF) + uesc(0xDFFF) + "\"") == "\xF4\x8F\xBF\xBF");  // U+10FFFF
    CHECK(str("\"" + uesc(0xD800) + uesc(0xDC00) + "\"") == "\xF0\x90\x80\x80");  // U+10000
    CHECK(str(R"("\/\b\f\r\t\"\\")") == "/\b\f\r\t\"\\");
}

TEST_CASE("escape and surrogate edge cases") {
    CHECK(str(R"("\ud800A")") == "\xEF\xBF\xBD" "A");
    CHECK(str(R"("\udc00")") == "\xEF\xBF\xBD");
    CHECK(str(R"("\ud800\ud800")") == "\xEF\xBF\xBD\xEF\xBF\xBD");
    expectError(R"("\u12G4")", 5);
    expectError(R"("\u12")", 5);
    expectError(R"("\x")", 2);
    auto z = parse(R"("\u0000")");
    REQUIRE(z.has_value());
    CHECK(z->asString() == std::string_view("\0", 1));
    CHECK(z->dump() == R"("\u0000")");
}

TEST_CASE("invalid UTF-8 in strings becomes U+FFFD") {
    CHECK(str("\"a\xFF" "b\"") == "a\xEF\xBF\xBD" "b");
    CHECK(str("\"\xC3\xA9\"") == "\xC3\xA9");
    CHECK(str("\"\xF0\x9F\x98\x80\"") == "\xF0\x9F\x98\x80");
}

TEST_CASE("invalid UTF-8 forms each become U+FFFD") {
    const std::string r = "\xEF\xBF\xBD";
    CHECK(str("\"\xC0\x80\"") == r + r);
    CHECK(str("\"\xE0\x80\x80\"") == r + r + r);
    CHECK(str("\"\xED\xA0\x80\"") == r + r + r);
    CHECK(str("\"\xF4\x90\x80\x80\"") == r + r + r + r);
    CHECK(str("\"\xE2\x82\"") == r + r);
    // Truncated at the end of the input: the string is unterminated.
    expectError("\"\xE2\x82", 3);
}

TEST_CASE("an object of 200 000 keys parses in linear-ish time") {
    constexpr std::size_t n = 200000;
    std::string text = "{";
    for (std::size_t i = 0; i < n; ++i) {
        if (i != 0) text += ',';
        text += "\"k" + std::to_string(i) + "\":" + std::to_string(i);
    }
    const std::string distinct = text + "}";
    const auto before = wb::code::detail::jsonKeyComparisons();
    auto j = parse(distinct);
    REQUIRE(j.has_value());
    CHECK(wb::code::detail::jsonKeyComparisons() - before < n * 40);
    CHECK(j->size() == n);
    CHECK((*j)["k0"].asInt() == 0);

    auto dup = parse(text + ",\"k0\":-1}");
    REQUIRE(dup.has_value());
    CHECK(dup->size() == n);
    CHECK((*dup)["k0"].asInt() == -1);
    CHECK((*dup)["k199999"].asInt() == 199999);

    auto small = parse(R"({"a":1,"b":2,"c":3,"d":4,"e":5,"f":6,"g":7,"h":8,"a":9})");
    REQUIRE(small.has_value());
    CHECK(small->size() == 8);
    CHECK((*small)["a"].asInt() == 9);
}

TEST_CASE("dump of large integral doubles") {
    const std::string big = Json(1e300).dump();
    auto back = parse(big);
    REQUIRE(back.has_value());
    CHECK(back->asDouble() == 1e300);
    CHECK(big.find('e') != std::string::npos);
    CHECK(Json(9007199254740991.0).dump() == "9007199254740991");
    CHECK(Json(-9007199254740991.0).dump() == "-9007199254740991");
    CHECK(Json(4.0).dump() == "4");
    CHECK(Json(9007199254740992.0).dump() == "9007199254740992");
    CHECK(Json(std::numeric_limits<double>::infinity()).dump() == "null");
    CHECK(Json(std::nan("")).dump() == "null");
    CHECK(Json(1e19).dump().find("e+19") != std::string::npos);
}

TEST_CASE("doubles round-trip exactly and extreme literals parse") {
    std::mt19937_64 rng(12345);
    int checked = 0;
    while (checked < 10000) {
        const std::uint64_t bits = rng();
        double x;
        std::memcpy(&x, &bits, sizeof x);
        if (!std::isfinite(x)) continue;
        auto back = parse(Json(x).dump());
        REQUIRE(back.has_value());
        REQUIRE(back->asDouble() == x);
        ++checked;
    }
    auto max = parse("1.7976931348623158e308");
    REQUIRE(max.has_value());
    CHECK(max->asDouble() == std::numeric_limits<double>::max());
    JsonError e;
    CHECK(!parse("1.8e308", &e).has_value());
    CHECK(e.message == "number out of range");
    auto denorm = parse("5e-324");
    REQUIRE(denorm.has_value());
    CHECK(denorm->asDouble() == std::numeric_limits<double>::denorm_min());
    CHECK(parse("0.1")->asDouble() == 0.1);
    CHECK(parse("123456789.123456789e-3")->asDouble() == 123456.789123456789);
    // A very long mantissa rounds like the exact value.
    CHECK(parse("0." + std::string(60, '3'))->asDouble() == 1.0 / 3.0);
}

TEST_CASE("strict grammar errors report their offset") {
    expectError("[1,]", 3);
    expectError("NaN", 0);
    expectError("01", 1);
    expectError("\"a\tb\"", 2);
    expectError("{\"a\":1}x", 7);
    expectError("\"abc", 4);
    expectError("", 0);
    expectError("  ", 2);
    expectError("{\"a\":1,}", 7);
    expectError("{\"a\" 1}", 5);
    expectError("{a:1}", 1);
    expectError("[1 2]", 3);
    expectError("[1", 2);
    expectError("tru", 0);
    expectError("// c\n1", 0);
    CHECK(parse(" \t\r\n[ 1 , { } , [ ] ] \n").has_value());
}

TEST_CASE("depth and size limits are errors, not crashes") {
    JsonError e;
    CHECK(!parse(std::string(10000, '['), &e).has_value());
    CHECK(e.message == "nested too deeply");
    std::string nestedObjects;
    for (int i = 0; i < 10000; ++i) nestedObjects += "{\"a\":";
    CHECK(!parse(nestedObjects, &e).has_value());
    CHECK(e.message == "nested too deeply");
    // maxDepth is clamped: a host asking for 30 000 still gets an error, not a stack overflow.
    JsonLimits huge;
    huge.maxDepth = 30000;
    CHECK(!parseJson(std::string(20000, '['), &e, huge).has_value());
    CHECK(e.message == "nested too deeply");
    // Exactly at the limit is fine.
    JsonLimits lim;
    lim.maxDepth = 3;
    CHECK(parseJson("[[[1]]]", nullptr, lim).has_value());
    CHECK(!parseJson("[[[[1]]]]", &e, lim).has_value());
    JsonLimits small;
    small.maxBytes = 8;
    CHECK(!parseJson("\"0123456789\"", &e, small).has_value());
    CHECK(e.message == "input too large");
    CHECK(parseJson("\"012345\"", nullptr, small).has_value());
}

TEST_CASE("the value budget bounds hostile input") {
    JsonError e;
    JsonLimits lim;
    lim.maxValues = 5;
    CHECK(parseJson("[1,2,3,4]", nullptr, lim).has_value());  // five values
    CHECK(!parseJson("[1,2,3,4,5]", &e, lim).has_value());
    CHECK(e.message == "too many values");
    CHECK(!parseJson(R"({"a":[1,2],"b":{"c":3}})", &e, lim).has_value());
    // A completion-shaped answer of 50 000 items fits the default budget.
    std::string text = "[";
    for (int i = 0; i < 50000; ++i) {
        if (i != 0) text += ',';
        text += R"({"label":"item)" + std::to_string(i) +
                R"(","kind":3,"detail":"d","textEdit":{"newText":"x","range":{"start":{"line":1,"character":2},"end":{"line":1,"character":4}}}})";
    }
    text += "]";
    auto j = parse(text, &e);
    REQUIRE(j.has_value());
    CHECK(j->size() == 50000);
    CHECK(sizeof(Json) <= 48);
}

TEST_CASE("dump escapes controls and keeps UTF-8") {
    CHECK(Json("a\x01\"\xC3\xA9").dump() == "\"a\\u0001\\\"\xC3\xA9\"");
    CHECK(Json("\b\f\n\r\t\\/").dump() == "\"\\b\\f\\n\\r\\t\\\\/\"");
    CHECK(Json(std::string("\xFF\xC0\x80")).dump() == "\"\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\"");
}

TEST_CASE("duplicate keys keep the last and set replaces in place") {
    auto j = parse(R"({"a":1,"b":2,"a":3})");
    REQUIRE(j.has_value());
    CHECK(j->size() == 2);
    CHECK((*j)["a"].asInt() == 3);
    CHECK(j->dump() == R"({"a":3,"b":2})");
    Json o = Json::object();
    o.set("x", 1).set("y", 2).set("x", 3);
    CHECK(o.dump() == R"({"x":3,"y":2})");
    Json a = Json::array();
    a.push(1).push("s").push(nullptr).push(true).push(Json::object());
    CHECK(a.dump() == R"([1,"s",null,true,{}])");
    CHECK(Json(3) == Json(3.0));
    CHECK(!(Json(3) == Json("3")));
    CHECK(parse("[1,{\"a\":[]}]") == parse("[1.0, {\"a\" : []}]"));
}

TEST_CASE("dump is locale-independent") {
    const char* old = std::setlocale(LC_NUMERIC, nullptr);
    const std::string saved = old != nullptr ? old : "C";
    if (std::setlocale(LC_NUMERIC, "de_DE.UTF-8") != nullptr) {
        CHECK(Json(1.5).dump() == "1.5");
        auto j = parse("1.5");
        REQUIRE(j.has_value());
        CHECK(j->asDouble() == 1.5);
        std::setlocale(LC_NUMERIC, saved.c_str());
    }
    CHECK(Json(1.5).dump() == "1.5");
}
