#include "access_atspi_text.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>

#include "access_map.hpp"
#include "access_map_desktop.hpp"
#include "access_text.hpp"
#include "utf8_decode.hpp"

namespace wb::native::detail::atspi_text {

namespace {

constexpr const char* kErrUnknownMethod = "org.freedesktop.DBus.Error.UnknownMethod";
constexpr const char* kErrInvalidArgs = "org.freedesktop.DBus.Error.InvalidArgs";

int sizeOf(std::string_view s) { return static_cast<int>(s.size()); }

// AtspiTextGranularity (GetStringAtOffset): 0 char, 1 word, 2 sentence (no sentence unit: a
// line), 3 line, 4 paragraph.
std::optional<TextUnit> unitOfGranularity(std::uint32_t g) {
    switch (g) {
    case 0: return TextUnit::Character;
    case 1: return TextUnit::Word;
    case 2:
    case 3: return TextUnit::Line;
    case 4: return TextUnit::Paragraph;
    default: return std::nullopt;
    }
}

// AtspiTextBoundaryType (GetText*Offset): 0 char; 1 and 2 word start and end; 3 and 4 sentence
// start and end (a line); 5 and 6 line start and end. A start and an end boundary give the same
// unit: unitAt's (a word with the spaces after it, a line with its '\n').
std::optional<TextUnit> unitOfBoundary(std::uint32_t b) {
    switch (b) {
    case 0: return TextUnit::Character;
    case 1:
    case 2: return TextUnit::Word;
    case 3:
    case 4:
    case 5:
    case 6: return TextUnit::Line;
    default: return std::nullopt;
    }
}

// A code point offset as a byte offset into `text`, clamped to [0, size].
int byteAt(std::string_view text, std::int32_t cp) { return cp <= 0 ? 0 : byteOfCodePoint(text, cp); }

// Writes (s text, i start, i end) for the byte range [start, end).
void writeSpan(dbus::Writer& w, std::string_view text, int start, int end) {
    w.str(text.substr(static_cast<std::size_t>(start), static_cast<std::size_t>(end - start)))
        .i32(codePointOffset(text, start))
        .i32(codePointOffset(text, end));
}

// The unit before or after the one holding `byte` (empty at the text's start or end).
ByteRange unitBefore(std::string_view text, int byte, TextUnit unit) {
    const int current = byte >= sizeOf(text) ? sizeOf(text) : unitAt(text, byte, unit).start;
    if (current == 0) return {0, 0};
    int at = current;
    moveByUnits(text, at, unit, -1);
    const ByteRange r = unitAt(text, at, unit);
    return {r.start, std::min(r.end, current)};
}
ByteRange unitAfter(std::string_view text, int byte, TextUnit unit) {
    const int size = sizeOf(text);
    const int next = byte >= size ? size : unitAt(text, byte, unit).end;
    if (next >= size) return {size, size};
    return unitAt(text, next, unit);
}

bool hasSelection(const NodeText& t) {
    return t.selectionStart >= 0 && t.selectionEnd >= 0 && t.selectionStart != t.selectionEnd;
}

// A SetSelection of code points [start, end) as bytes into the value; false when the node has no
// SetSelection or an offset is negative.
bool select(const TextCall& t, std::int32_t start, std::int32_t end) {
    if (!t.info.actions.has(AccessAction::SetSelection) || start < 0 || end < 0) return false;
    const std::string_view value = t.info.value;
    t.post(AccessAction::SetSelection, AccessArgs{{}, byteAt(value, start), byteAt(value, end)});
    return true;
}

// Whether byte `i` starts a code point of `s` (or is its end).
bool isBoundary(std::string_view s, std::size_t i) {
    const int at = static_cast<int>(i);
    return byteOfCodePoint(s, codePointOffset(s, at)) == at;
}

// Whether a node of this role that has no value shows its name as its text.
bool showsName(AccessRole r) {
    return r == AccessRole::Text || r == AccessRole::Status || r == AccessRole::Heading || r == AccessRole::Link;
}

}  // namespace

bool isTextRole(AccessRole r) {
    return r == AccessRole::TextField || r == AccessRole::TextArea || r == AccessRole::SpinButton || showsName(r);
}

NodeText nodeText(const AccessInfo& info) {
    if (info.value.empty() && showsName(info.role)) return {info.name, -1, -1};
    const int size = sizeOf(info.value);
    const auto clamp = [size](int b) { return b < 0 ? -1 : std::min(b, size); };
    return {info.value, clamp(info.selectionStart), clamp(info.selectionEnd)};
}

std::vector<std::string_view> textPropertyNames() { return {"CharacterCount", "CaretOffset"}; }

void writeTextProperty(dbus::Writer& w, const AccessInfo& info, std::string_view name) {
    const NodeText t = nodeText(info);
    std::int32_t v = 0;
    if (name == "CharacterCount")
        v = codePointCount(t.text);
    else if (name == "CaretOffset")
        v = t.selectionEnd < 0 ? -1 : codePointOffset(t.text, t.selectionEnd);
    w.beginVariant("i").i32(v).end();
}

const char* textMethod(DBusMessage* call, std::string_view member, const TextCall& t, dbus::Writer& w) {
    dbus::Reader r(call);
    const NodeText node = nodeText(t.info);
    const std::string_view text = node.text;
    const int count = codePointCount(text);
    if (member == "GetText") {
        std::int32_t start = 0, end = 0;
        if (!r.readI32(start) || !r.readI32(end)) return kErrInvalidArgs;
        // end -1 (or past the end): to the end.
        const int b0 = byteAt(text, start);
        const int b1 = end < 0 ? sizeOf(text) : byteAt(text, end);
        w.str(b1 > b0 ? text.substr(static_cast<std::size_t>(b0), static_cast<std::size_t>(b1 - b0))
                      : std::string_view());
    } else if (member == "GetCharacterAtOffset") {
        std::int32_t offset = 0;
        if (!r.readI32(offset)) return kErrInvalidArgs;
        // 0 outside the text.
        const int b = byteAt(text, offset);
        const char32_t cp = offset < 0 || b >= sizeOf(text) ? 0 : codePointAt(text, static_cast<std::size_t>(b)).value;
        w.i32(static_cast<std::int32_t>(cp));
    } else if (member == "GetStringAtOffset" || member == "GetTextAtOffset" || member == "GetTextBeforeOffset" ||
               member == "GetTextAfterOffset") {
        std::int32_t offset = 0;
        std::uint32_t kind = 0;
        if (!r.readI32(offset) || !r.readU32(kind)) return kErrInvalidArgs;
        const std::optional<TextUnit> unit =
            member == "GetStringAtOffset" ? unitOfGranularity(kind) : unitOfBoundary(kind);
        if (!unit) return kErrInvalidArgs;
        const int b = byteAt(text, offset);
        const ByteRange span = member == "GetTextBeforeOffset" ? unitBefore(text, b, *unit)
                               : member == "GetTextAfterOffset" ? unitAfter(text, b, *unit)
                                                                : unitAt(text, b, *unit);
        writeSpan(w, text, span.start, span.end);
    } else if (member == "GetNSelections") {
        w.i32(hasSelection(node) ? 1 : 0);
    } else if (member == "GetSelection") {
        std::int32_t n = 0;
        if (!r.readI32(n)) return kErrInvalidArgs;
        int s = 0, e = 0;
        if (n == 0 && hasSelection(node)) {
            s = codePointOffset(text, std::min(node.selectionStart, node.selectionEnd));
            e = codePointOffset(text, std::max(node.selectionStart, node.selectionEnd));
        }
        w.i32(s).i32(e);
    } else if (member == "SetSelection") {
        std::int32_t n = 0, start = 0, end = 0;
        if (!r.readI32(n) || !r.readI32(start) || !r.readI32(end)) return kErrInvalidArgs;
        w.boolean(n == 0 && select(t, start, end));
    } else if (member == "AddSelection") {
        // One selection: adding one replaces it.
        std::int32_t start = 0, end = 0;
        if (!r.readI32(start) || !r.readI32(end)) return kErrInvalidArgs;
        w.boolean(select(t, start, end));
    } else if (member == "RemoveSelection") {
        // Collapses the selection to the caret.
        std::int32_t n = 0;
        if (!r.readI32(n)) return kErrInvalidArgs;
        const bool can = n == 0 && hasSelection(node) && t.info.actions.has(AccessAction::SetSelection);
        if (can) t.post(AccessAction::SetSelection, AccessArgs{{}, node.selectionEnd, node.selectionEnd});
        w.boolean(can);
    } else if (member == "SetCaretOffset") {
        std::int32_t offset = 0;
        if (!r.readI32(offset)) return kErrInvalidArgs;
        w.boolean(select(t, offset, offset));
    } else if (member == "GetCharacterExtents" || member == "GetRangeExtents") {
        // No per-character rects: the node's extents.
        std::int32_t a = 0, b = 0;
        std::uint32_t coordType = 0;
        if (!r.readI32(a) || (member == "GetRangeExtents" && !r.readI32(b)) || !r.readU32(coordType))
            return kErrInvalidArgs;
        const std::array<int, 4> e = t.extents(coordType);
        w.i32(e[0]).i32(e[1]).i32(e[2]).i32(e[3]);
    } else if (member == "GetOffsetAtPoint") {
        std::int32_t x = 0, y = 0;
        std::uint32_t coordType = 0;
        if (!r.readI32(x) || !r.readI32(y) || !r.readU32(coordType)) return kErrInvalidArgs;
        w.i32(-1);
    } else if (member == "GetAttributes" || member == "GetAttributeRun") {
        // No text attributes: one empty run over the whole text.
        std::int32_t offset = 0;
        if (!r.readI32(offset)) return kErrInvalidArgs;
        w.beginArray("{ss}").end().i32(0).i32(count);
    } else if (member == "GetDefaultAttributes") {
        w.beginArray("{ss}").end();
    } else {
        return kErrUnknownMethod;
    }
    return nullptr;
}

// SetTextContents is a SetText; InsertText and DeleteText are a SetText of the edited value (not
// on a password field, whose value the node does not hold; a DeleteText of an empty span posts
// nothing and answers true). A node whose SetText replaces a text the client cannot read lists no
// EditableText (atspiInterfaces). The clipboard is out of reach of the bridge thread (a reader copies
// through its own): CutText and PasteText answer false, CopyText (no out argument) an empty reply.
const char* editableTextMethod(DBusMessage* call, std::string_view member, const TextCall& t, dbus::Writer& w) {
    dbus::Reader r(call);
    const bool canSet = shownTextActions(t.info).has(AccessAction::SetText);
    const bool canEdit = canSet && !t.info.states.password;
    const std::string_view value = editableValue(t.info);
    if (member == "SetTextContents") {
        std::string_view text;
        if (!r.readString(text)) return kErrInvalidArgs;
        if (canSet) t.post(AccessAction::SetText, AccessArgs{std::string(text), 0, 0});
        w.boolean(canSet);
    } else if (member == "InsertText") {
        // length: the code points of `text` to insert (negative: all of it).
        std::int32_t position = 0, length = 0;
        std::string_view text;
        if (!r.readI32(position) || !r.readString(text) || !r.readI32(length)) return kErrInvalidArgs;
        const bool can = canEdit && position >= 0;
        if (can) {
            const auto at = static_cast<std::size_t>(byteAt(value, position));
            const std::string_view piece =
                length < 0 ? text : text.substr(0, static_cast<std::size_t>(byteAt(text, length)));
            std::string edited(value.substr(0, at));
            edited += piece;
            edited += value.substr(at);
            t.post(AccessAction::SetText, AccessArgs{std::move(edited), 0, 0});
        }
        w.boolean(can);
    } else if (member == "DeleteText") {
        // end -1 (or past the end): to the end.
        std::int32_t start = 0, end = 0;
        if (!r.readI32(start) || !r.readI32(end)) return kErrInvalidArgs;
        const int b0 = byteAt(value, start);
        const int b1 = end < 0 ? sizeOf(value) : byteAt(value, end);
        const bool can = canEdit && start >= 0 && b0 <= b1;
        // An empty span (one past the end, say) changes nothing: no SetText, no undo step.
        if (can && b0 < b1) {
            std::string edited(value.substr(0, static_cast<std::size_t>(b0)));
            edited += value.substr(static_cast<std::size_t>(b1));
            t.post(AccessAction::SetText, AccessArgs{std::move(edited), 0, 0});
        }
        w.boolean(can);
    } else if (member == "CopyText" || member == "CutText") {
        std::int32_t start = 0, end = 0;
        if (!r.readI32(start) || !r.readI32(end)) return kErrInvalidArgs;
        if (member == "CutText") w.boolean(false);  // CopyText has no out argument: an empty reply
    } else if (member == "PasteText") {
        std::int32_t position = 0;
        if (!r.readI32(position)) return kErrInvalidArgs;
        w.boolean(false);
    } else {
        return kErrUnknownMethod;
    }
    return nullptr;
}

TextChange textChange(std::string_view before, std::string_view after) {
    const std::size_t shorter = std::min(before.size(), after.size());
    std::size_t prefix = 0;
    while (prefix < shorter && before[prefix] == after[prefix]) ++prefix;
    // Back to a code point start in both (a sequence the two share only in part is in the span).
    for (;;) {
        const int at = static_cast<int>(prefix);
        const int b = std::min(byteOfCodePoint(before, codePointOffset(before, at)),
                               byteOfCodePoint(after, codePointOffset(after, at)));
        if (b == at) break;
        prefix = static_cast<std::size_t>(b);
    }
    std::size_t suffix = 0;
    while (suffix < shorter - prefix && before[before.size() - 1 - suffix] == after[after.size() - 1 - suffix])
        ++suffix;
    while (suffix > 0 && (!isBoundary(before, before.size() - suffix) || !isBoundary(after, after.size() - suffix)))
        --suffix;
    TextChange c;
    c.offset = codePointOffset(before, static_cast<int>(prefix));
    c.removed = before.substr(prefix, before.size() - suffix - prefix);
    c.inserted = after.substr(prefix, after.size() - suffix - prefix);
    c.removedLength = codePointCount(c.removed);
    c.insertedLength = codePointCount(c.inserted);
    return c;
}

}  // namespace wb::native::detail::atspi_text
