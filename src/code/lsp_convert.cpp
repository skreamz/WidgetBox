// LSP JSON <-> widgetbox::code types.
#include "lsp_convert.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wb::code::detail {


std::size_t utf16Units(std::string_view text) {
    std::size_t n = 0;
    for (const char ch : text) {
        const auto b = static_cast<unsigned char>(ch);
        if ((b & 0xC0) != 0x80) n += b >= 0xF0 ? 2 : 1;
    }
    return n;
}

Json toLspPosition(const TextDocument& doc, TextPosition p, bool utf8) {
    const TextPosition c = doc.clamp(p);
    Json out = Json::object();
    out.set("line", c.line);
    out.set("character", utf8 ? c.column : doc.utf16Column(c));
    return out;
}

TextPosition fromLspPosition(const TextDocument& doc, const Json& pos, bool utf8) {
    const std::size_t line = lspNumber(pos["line"]);
    const std::size_t character = lspNumber(pos["character"]);
    if (line >= doc.lineCount()) return doc.endPosition();
    if (utf8) return doc.clamp({line, character});  // clamped to the line, snapped back to a code point
    return doc.clamp(doc.fromUtf16(line, character));
}

TextRange fromLspRange(const TextDocument& doc, const Json& range, bool utf8) {
    TextPosition a = fromLspPosition(doc, range["start"], utf8);
    TextPosition b = fromLspPosition(doc, range["end"], utf8);
    if (b < a) std::swap(a, b);
    return {a, b};
}

std::vector<Diagnostic> toDiagnostics(const TextDocument& doc, const Json& diagnostics, bool utf8) {
    return toDiagnostics(diagnostics, [&](const Json& pos) { return fromLspPosition(doc, pos, utf8); });
}

std::vector<Diagnostic> toDiagnostics(const Json& diagnostics, const std::function<TextPosition(const Json&)>& position) {
    std::vector<Diagnostic> out;
    out.reserve(diagnostics.asArray().size());
    for (const Json& d : diagnostics.asArray()) {
        if (d.type() != Json::Type::Object) continue;
        Diagnostic x;
        TextPosition a = position(d["range"]["start"]);
        TextPosition b = position(d["range"]["end"]);
        if (b < a) std::swap(a, b);
        x.range = {a, b};
        const std::int64_t severity = d["severity"].asInt(1);
        x.severity = severity >= 1 && severity <= 4 ? static_cast<Severity>(severity) : Severity::Error;
        x.message = std::string(d["message"].asString());
        x.source = std::string(d["source"].asString());
        const Json& code = d["code"];
        if (code.type() == Json::Type::String) {
            x.code = std::string(code.asString());
        } else if (code.type() == Json::Type::Int || code.type() == Json::Type::Double) {
            x.code = code.dump();
        }
        out.push_back(std::move(x));
    }
    return out;
}

std::size_t lspNumber(const Json& v) {
    if (v.type() == Json::Type::Double) {
        const double d = v.asDouble();
        if (!(d > 0)) return 0;
        if (d >= 9.0e15) return static_cast<std::size_t>(9.0e15);
        return static_cast<std::size_t>(d);
    }
    const std::int64_t i = v.asInt(0);
    return i < 0 ? 0 : static_cast<std::size_t>(i);
}

}  // namespace wb::code::detail
