#pragma once
// LSP JSON <-> widgetbox::code types (internal). Positions are converted with the document they
// belong to: to the server in UTF-16 units (TextDocument::utf16Column) or, when the server chose
// utf-8, as the byte column; from the server through TextDocument::fromUtf16 or the byte column
// snapped back to a code-point boundary. A line past the last one gives the document's end, and
// every position read goes through TextDocument::clamp. UI thread only (they read documents).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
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

// Many server positions of `doc` at once (as fromLspPosition each): they are sorted by line and
// character, and each line's text is read and walked once, so a batch costs O(the lines' lengths
// + positions log positions) in either encoding, never O(line length) per position (thousands of
// completion items or formatting edits on one long line).
std::vector<TextPosition> fromLspPositions(const TextDocument& doc, const std::vector<const Json*>& positions,
                                           bool utf8);

// The most additional text edits a completion item keeps (the rest are dropped).
inline constexpr std::size_t kMaxAdditionalEdits = 100;
// The most locations a definition answer keeps (the rest are dropped).
inline constexpr std::size_t kMaxLocations = 1000;
// The most trigger characters kept per list (completion; signature help's trigger and retrigger
// characters together); later ones are ignored.
inline constexpr std::size_t kMaxTriggerCharacters = 64;

// textDocument/completion's result (CompletionItem[] or CompletionList): at most `maxItems`
// items are converted (`incomplete` set when more came, or when the list says so). Per item:
// label, kind (outside 1..25: Text), detail, documentation (a string or MarkupContent, markdown
// made plain), sortText, filterText, the text (textEdit.newText, an InsertReplaceEdit's too, else
// insertText), snippet (insertTextFormat 2), and, only when `sameRevision` (the document is
// still at the request's revision), the textEdit's range (an InsertReplaceEdit's `insert`) and
// additionalTextEdits (at most kMaxAdditionalEdits per item; the rest are dropped and counted in
// *truncated when given).
CompletionResult toCompletion(const TextDocument& doc, const Json& result, bool utf8, bool sameRevision,
                              std::size_t maxItems, std::size_t* truncated = nullptr);
// textDocument/hover's result: contents (MarkupContent, MarkedString or MarkedString[]) made
// plain; a hover that is one code fence (or one {language, value}) only keeps its language. What
// came out of fences is in codeParts. The range only when `sameRevision`. Null, or empty contents:
// nullopt.
std::optional<HoverInfo> toHover(const TextDocument& doc, const Json& result, bool utf8, bool sameRevision);
// textDocument/signatureHelp's result: labels, documentation (with the code from its fences),
// parameters (a [start, end) UTF-16 offset pair into the label, converted to bytes, or a string:
// its first occurrence after the previous string label's; once one is not found, later string
// labels get no range), the active signature and parameter (a signature's own activeParameter wins). Null or no
// signatures: nullopt. Linear in each label and its parameter count (one sorted sweep for the
// offsets); the I/O thread caps the counts (RpcConnection::kMaxSignatures and
// kMaxSignatureParameters).
std::optional<SignatureHelpInfo> toSignatureHelp(const Json& result);
// textDocument/definition's result (Location, Location[] or LocationLink[]): a location in `uri`
// (this document) is converted with `doc` (ColumnUnits::Utf8Bytes); one in another uri keeps the
// server's line and character, in ColumnUnits::Utf8Bytes when `utf8`, else Utf16. At most
// kMaxLocations.
std::vector<Location> toLocations(const TextDocument& doc, std::string_view uri, const Json& result, bool utf8);
// textDocument/formatting's TextEdit[] as replacements in `doc`.
std::vector<TextReplace> toEdits(const TextDocument& doc, const Json& result, bool utf8);
// Markdown as plain text: drops `**`, `__`, the backticks of inline code (its text kept as is),
// heading `#`s and link targets ([text](url) becomes text); keeps fenced code's lines as they
// are (the fence lines dropped) and stores the first fence's language in *fenceLanguage (when
// given; empty when there is none). Trailing blank lines are dropped.
std::string markdownToPlain(std::string_view markdown, std::string* fenceLanguage);

// Test hooks (process-wide, relaxed): the bytes markdownToPlain read (every markdown conversion:
// hovers and documentation), the bytes fromLspPositions read and walked plus one per position,
// and the bytes toSignatureHelp read of labels and string parameter labels plus one per offset.
// All grow linearly with their input.
std::uint64_t markdownUnitsScanned();
std::uint64_t positionUnitsScanned();
std::uint64_t signatureUnitsScanned();

// A line or character number from the server: negative, missing or non-numeric reads as 0.
std::size_t lspNumber(const Json& v);
// UTF-16 code units in valid UTF-8 `text` (a code point above U+FFFF counts 2).
std::size_t utf16Units(std::string_view text);

}  // namespace wb::code::detail
