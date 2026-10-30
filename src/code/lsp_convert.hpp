#pragma once
// LSP JSON <-> widgetbox::code types (internal). Positions are converted with the document they
// belong to: to the server in UTF-16 units (TextDocument::utf16Column) or, when the server chose
// utf-8, as the byte column; from the server through TextDocument::fromUtf16 or the byte column
// snapped back to a code-point boundary. A line past the last one gives the document's end, and
// every position read goes through TextDocument::clamp. UI thread only (they read documents).

#include <cstddef>
#include <string_view>
#include <vector>

#include "widgetbox/code/json.hpp"
#include "widgetbox/code/language_service.hpp"
#include "widgetbox/text_document.hpp"

namespace wb::code::detail {

// {"line", "character"} of `p` (clamped to the document).
Json toLspPosition(const TextDocument& doc, TextPosition p, bool utf8);
// A server position in `doc`: negative or missing numbers read as 0.
TextPosition fromLspPosition(const TextDocument& doc, const Json& pos, bool utf8);
// A server range in `doc` (start <= end).
TextRange fromLspRange(const TextDocument& doc, const Json& range, bool utf8);
// textDocument/publishDiagnostics' `diagnostics` array: range, severity (Error when missing or
// outside 1..4), message, source, and code (a string, or a number written in decimal).
std::vector<Diagnostic> toDiagnostics(const TextDocument& doc, const Json& diagnostics, bool utf8);
// The same with the positions converted already: two per diagnostic object (start, end), in
// order (ranges ordered start <= end).
std::vector<Diagnostic> toDiagnostics(const Json& diagnostics, const std::vector<TextPosition>& positions);

// A line or character number from the server: negative, missing or non-numeric reads as 0.
std::size_t lspNumber(const Json& v);
// UTF-16 code units in valid UTF-8 `text` (a code point above U+FFFF counts 2).
std::size_t utf16Units(std::string_view text);

}  // namespace wb::code::detail
