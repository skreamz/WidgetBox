// LSP JSON <-> widgetbox::code types.
#include "lsp_convert.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/code/uri.hpp"

namespace wb::code::detail {

namespace {

std::size_t utf8Length(unsigned char c) { return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }

std::string_view trimmed(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r'))
        s.remove_suffix(1);
    return s;
}

bool isAsciiPunct(char c) {
    return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') || (c >= '[' && c <= '`') || (c >= '{' && c <= '~');
}

// A fence line (up to three spaces, then three or more backticks or tildes): its character and
// length, and the info string after it.
struct Fence {
    char ch = 0;
    std::size_t length = 0;
    std::string_view info;
};

std::optional<Fence> fenceOf(std::string_view line) {
    std::size_t i = 0;
    while (i < line.size() && i < 3 && line[i] == ' ') ++i;
    if (i >= line.size() || (line[i] != '`' && line[i] != '~')) return std::nullopt;
    const char ch = line[i];
    std::size_t n = 0;
    while (i + n < line.size() && line[i + n] == ch) ++n;
    if (n < 3) return std::nullopt;
    return Fence{ch, n, trimmed(line.substr(i + n))};
}

std::atomic<std::uint64_t> g_markdownUnits{0};
std::atomic<std::uint64_t> g_positionUnits{0};
std::atomic<std::uint64_t> g_signatureUnits{0};

// Inline markdown of one line as plain text (see markdownToPlain), in time linear in the line:
// backtick runs are found in one pass (a code span closes at the next run of the same length; a
// run whose first backtick is escaped opens with the rest of it, as in CommonMark),
// and once a search for a link's "](" or ")" fails no later '[' on the line can make a link, so
// no further search is made. `scanned` counts the bytes read.
void inlinePlain(std::string_view s, std::string& out, std::uint64_t& scanned) {
    constexpr std::size_t npos = std::string_view::npos;
    struct Run {
        std::size_t pos, len, next;  // next: the index of the next run of the same length (npos)
    };
    std::vector<Run> runs;
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] != '`') {
            ++i;
            continue;
        }
        std::size_t n = 0;
        while (i + n < s.size() && s[i + n] == '`') ++n;
        runs.push_back({i, n, npos});
        i += n;
    }
    scanned += s.size();
    if (!runs.empty()) {
        std::unordered_map<std::size_t, std::size_t> later;  // length -> the next run's index
        for (std::size_t k = runs.size(); k-- > 0;) {
            const auto it = later.find(runs[k].len);
            if (it != later.end()) runs[k].next = it->second;
            later[runs[k].len] = k;
        }
    }
    std::unordered_map<std::size_t, std::vector<std::size_t>> byLen;  // run indices by length (built on use)
    std::size_t r = 0;   // the first run not before i
    bool links = true;   // false once no later '[' can make a link
    std::size_t i = 0;
    while (i < s.size()) {
        ++scanned;
        const char c = s[i];
        if (c == '\\' && i + 1 < s.size() && isAsciiPunct(s[i + 1])) {
            out += s[i + 1];
            i += 2;
        } else if (c == '`') {
            while (r < runs.size() && runs[r].pos < i) ++r;
            std::size_t len = 0, next = npos;
            if (r < runs.size() && runs[r].pos == i) {
                len = runs[r].len;
                next = runs[r].next;
            } else {
                // The rest of a run whose first backtick was escaped (CommonMark): a run of its
                // own, closed by the next run of its length (rare: looked up by length).
                const std::size_t k = r - 1;  // the run holding i
                len = runs[k].pos + runs[k].len - i;
                if (byLen.empty())
                    for (std::size_t q = 0; q < runs.size(); ++q) byLen[runs[q].len].push_back(q);
                const auto it = byLen.find(len);
                if (it != byLen.end()) {
                    const auto after = std::upper_bound(it->second.begin(), it->second.end(), k);
                    if (after != it->second.end()) next = *after;
                }
            }
            if (next == npos) {
                i += len;  // an unmatched run: dropped
                continue;
            }
            const std::size_t close = runs[next].pos;
            out.append(s.substr(i + len, close - i - len));  // code: as it is
            i = close + len;
        } else if ((c == '*' || c == '_') && i + 1 < s.size() && s[i + 1] == c) {
            i += 2;
        } else if (c == '[') {
            std::size_t mid = npos, end = npos;
            if (links) {
                mid = s.find("](", i + 1);
                if (mid == npos) {
                    scanned += s.size() - i;
                    links = false;
                } else {
                    end = s.find(')', mid + 2);
                    scanned += (end == npos ? s.size() : end) - i;
                    if (end == npos) links = false;
                }
            }
            if (end == npos) {
                out += c;
                ++i;
                continue;
            }
            inlinePlain(s.substr(i + 1, mid - i - 1), out, scanned);
            i = end + 1;
        } else {
            out += c;
            ++i;
        }
    }
}

// markdownToPlain, also telling whether the text is one fenced block and nothing else, and which bytes of the
// result came out of fences (`code`, in order).
std::string plainOf(std::string_view markdown, std::string* language, bool* onlyFence, std::vector<CodePart>* code) {
    std::string out;
    std::vector<CodePart> fenced;
    if (language) language->clear();
    bool sawFence = false, sawOther = false;
    std::optional<Fence> open;
    std::uint64_t scanned = 0;
    std::size_t at = 0;
    while (at <= markdown.size()) {
        std::size_t nl = markdown.find('\n', at);
        if (nl == std::string_view::npos) nl = markdown.size();
        std::string_view line = markdown.substr(at, nl - at);
        at = nl + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        scanned += line.size() + 1;
        if (open) {
            const std::optional<Fence> f = fenceOf(line);
            if (f && f->ch == open->ch && f->length >= open->length && f->info.empty()) {
                open.reset();
                fenced.back().end = out.size();
                continue;
            }
            out.append(line);
            out += '\n';
            continue;
        }
        if (const std::optional<Fence> f = fenceOf(line); f && (f->ch == '~' || f->info.find('`') == std::string_view::npos)) {
            if (sawFence) sawOther = true;  // a second block
            if (!sawFence && language) {
                const std::size_t sp = f->info.find_first_of(" \t{");
                *language = std::string(f->info.substr(0, sp));
            }
            sawFence = true;
            open = f;
            fenced.push_back({out.size(), out.size()});
            continue;
        }
        if (!trimmed(line).empty()) sawOther = true;
        // A heading's '#'s (and the space after them).
        std::size_t i = 0;
        while (i < line.size() && i < 3 && line[i] == ' ') ++i;
        std::size_t hashes = 0;
        while (i + hashes < line.size() && line[i + hashes] == '#') ++hashes;
        if (hashes >= 1 && hashes <= 6 && (i + hashes == line.size() || line[i + hashes] == ' ')) {
            line.remove_prefix(std::min(line.size(), i + hashes + 1));
        }
        inlinePlain(line, out, scanned);
        out += '\n';
    }
    if (open) fenced.back().end = out.size();  // never closed: code to the end
    // Leading and trailing blank lines (and trailing blanks) go.
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ' || out.back() == '\t')) out.pop_back();
    const std::size_t first = out.find_first_not_of('\n');
    const std::size_t dropped = first == std::string::npos ? out.size() : first;
    out.erase(0, dropped);
    if (code) {
        code->clear();
        for (const CodePart& f : fenced) {
            const CodePart kept{std::max(f.begin, dropped) - dropped,
                                std::min(std::max(f.end, dropped) - dropped, out.size())};
            if (kept.begin < kept.end) code->push_back(kept);
        }
    }
    if (onlyFence) *onlyFence = sawFence && !sawOther;
    g_markdownUnits.fetch_add(scanned, std::memory_order_relaxed);
    return out;
}

// A string (plain) or MarkupContent (markdown made plain) documentation. `code`: as plainOf.
std::string documentationOf(const Json& doc, std::vector<CodePart>* code) {
    if (doc.type() == Json::Type::String) return std::string(doc.asString());
    if (doc.type() != Json::Type::Object) return {};
    const std::string_view value = doc["value"].asString();
    if (doc["kind"].asString() == "markdown") return plainOf(value, nullptr, nullptr, code);
    return std::string(value);
}

bool sameUri(std::string_view a, std::string_view b) {
    if (a == b) return true;
    const std::optional<std::string> pa = uriToPath(a);
    if (!pa) return false;
    const std::optional<std::string> pb = uriToPath(b);
    return pb && *pa == *pb;
}

TextRange ordered(TextPosition a, TextPosition b) { return b < a ? TextRange{b, a} : TextRange{a, b}; }

// The first occurrence of `needle` (not empty) in `hay` at or after `from` (npos when none), by
// Knuth-Morris-Pratt: O(hay.size() - from + needle.size()) whatever the bytes, never the
// O(hay x needle) of a naive search. `border` is scratch space; `scanned` counts the bytes read.
std::size_t findLinear(std::string_view hay, std::string_view needle, std::size_t from,
                       std::vector<std::size_t>& border, std::uint64_t& scanned) {
    border.assign(needle.size(), 0);
    for (std::size_t i = 1, k = 0; i < needle.size(); ++i) {
        while (k > 0 && needle[i] != needle[k]) k = border[k - 1];
        if (needle[i] == needle[k]) ++k;
        border[i] = k;
    }
    scanned += needle.size();
    for (std::size_t i = from, k = 0; i < hay.size(); ++i) {
        while (k > 0 && hay[i] != needle[k]) k = border[k - 1];
        if (hay[i] == needle[k]) ++k;
        if (k == needle.size()) {
            scanned += i + 1 - from;
            return i + 1 - k;
        }
    }
    if (from < hay.size()) scanned += hay.size() - from;
    return std::string_view::npos;
}

// A signature's parameters in time linear in its label and their count: the [start, end) UTF-16
// offset pairs are sorted and the label is walked once for all of them (inside a surrogate pair:
// rounded down; past the end: the label's end); string labels are searched in order, each from
// the previous one's end (servers list parameters in order), and once one is not found no later
// string label is searched, so the label is read at most twice. `scanned` counts the bytes read
// plus one per offset.
std::vector<ParameterInfo> parametersOf(std::string_view label, const Json::Array& params, std::uint64_t& scanned) {
    struct Offset {
        std::size_t units, slot;  // slot: 2 * the parameter's index, + 1 for its end
    };
    std::vector<ParameterInfo> out;
    std::vector<Offset> offsets;
    std::vector<std::size_t> ranged;  // the parameters with an offset pair
    std::vector<std::size_t> border;
    std::size_t from = 0;
    bool searching = true;
    for (const Json& pj : params) {
        if (pj.type() != Json::Type::Object) continue;
        ParameterInfo p;
        const Json& l = pj["label"];
        if (l.type() == Json::Type::Array) {
            ranged.push_back(out.size());
            offsets.push_back({lspNumber(l[0]), 2 * out.size()});
            offsets.push_back({lspNumber(l[1]), 2 * out.size() + 1});
        } else if (const std::string_view text = l.asString(); searching && !text.empty()) {
            const std::size_t at = findLinear(label, text, from, border, scanned);
            if (at == std::string_view::npos) {
                searching = false;
            } else {
                p.begin = at;
                p.end = at + text.size();
                from = p.end;
            }
        }
        p.documentation = documentationOf(pj["documentation"], &p.documentationCode);
        out.push_back(std::move(p));
    }
    if (offsets.empty()) return out;
    std::sort(offsets.begin(), offsets.end(), [](const Offset& x, const Offset& y) { return x.units < y.units; });
    std::vector<std::size_t> at(2 * out.size());
    std::size_t byte = 0, units = 0;
    for (const Offset& o : offsets) {
        while (byte < label.size()) {
            const std::size_t len = utf8Length(static_cast<unsigned char>(label[byte]));
            const std::size_t w = len == 4 ? 2 : 1;
            if (units + w > o.units) break;
            units += w;
            byte += len;
            scanned += len;
        }
        at[o.slot] = std::min(byte, label.size());
    }
    scanned += offsets.size();
    for (const std::size_t k : ranged) {
        out[k].begin = std::min(at[2 * k], at[2 * k + 1]);
        out[k].end = std::max(at[2 * k], at[2 * k + 1]);
    }
    return out;
}

}  // namespace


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
    std::vector<TextPosition> positions;
    for (const Json& d : diagnostics.asArray()) {
        if (d.type() != Json::Type::Object) continue;
        positions.push_back(fromLspPosition(doc, d["range"]["start"], utf8));
        positions.push_back(fromLspPosition(doc, d["range"]["end"], utf8));
    }
    return toDiagnostics(diagnostics, positions);
}

std::vector<Diagnostic> toDiagnostics(const Json& diagnostics, const std::vector<TextPosition>& positions) {
    std::vector<Diagnostic> out;
    out.reserve(diagnostics.asArray().size());
    std::size_t k = 0;
    for (const Json& d : diagnostics.asArray()) {
        if (d.type() != Json::Type::Object) continue;
        Diagnostic x;
        TextPosition a = k < positions.size() ? positions[k] : TextPosition{};
        TextPosition b = k + 1 < positions.size() ? positions[k + 1] : a;
        k += 2;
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

std::vector<TextPosition> fromLspPositions(const TextDocument& doc, const std::vector<const Json*>& positions,
                                           bool utf8) {
    struct Item {
        std::size_t line, character, slot;
    };
    std::vector<Item> items;
    items.reserve(positions.size());
    for (std::size_t k = 0; k < positions.size(); ++k)
        items.push_back({lspNumber((*positions[k])["line"]), lspNumber((*positions[k])["character"]), k});
    std::sort(items.begin(), items.end(), [](const Item& x, const Item& y) {
        return x.line != y.line ? x.line < y.line : x.character < y.character;
    });
    std::vector<TextPosition> out(items.size());
    std::string text;
    std::size_t i = 0;
    while (i < items.size()) {
        const std::size_t line = items[i].line;
        std::size_t j = i;
        while (j < items.size() && items[j].line == line) ++j;
        if (line >= doc.lineCount()) {
            for (std::size_t k = i; k < j; ++k) out[items[k].slot] = doc.endPosition();
            i = j;
            continue;
        }
        if (utf8) {
            // The byte column, clamped to the line and snapped back to a code point.
            for (std::size_t k = i; k < j; ++k) out[items[k].slot] = doc.clamp({line, items[k].character});
            i = j;
            continue;
        }
        doc.lineText(line, text);
        std::uint64_t scanned = text.size() + (j - i);  // added once per line
        std::size_t byte = 0, units = 0;
        for (std::size_t k = i; k < j; ++k) {
            // UTF-16 units, walked on from the previous target (inside a surrogate pair: rounded
            // down; past the end: the line's end).
            const std::size_t target = items[k].character;
            while (byte < text.size()) {
                const std::size_t len = utf8Length(static_cast<unsigned char>(text[byte]));
                const std::size_t w = len == 4 ? 2 : 1;
                if (units + w > target) break;
                units += w;
                byte += len;
                scanned += len;
            }
            out[items[k].slot] = doc.clamp({line, std::min(byte, text.size())});
        }
        g_positionUnits.fetch_add(scanned, std::memory_order_relaxed);
        i = j;
    }
    return out;
}

CompletionResult toCompletion(const TextDocument& doc, const Json& result, bool utf8, bool sameRevision,
                              std::size_t maxItems, std::size_t* truncated) {
    CompletionResult out;
    const Json* list = nullptr;
    if (result.type() == Json::Type::Array) {
        list = &result;
    } else if (result.type() == Json::Type::Object) {
        list = &result["items"];
        out.incomplete = result["isIncomplete"].asBool(false);
    } else {
        return out;
    }
    const Json::Array& items = list->asArray();
    const std::size_t n = std::min(items.size(), maxItems);
    if (items.size() > maxItems) out.incomplete = true;
    out.items.reserve(n);
    // Ranges are converted in one batch: [item index, edit index or npos for the textEdit, start
    // position, end position], then filled in.
    struct Pending {
        std::size_t item, edit;
    };
    std::vector<Pending> pending;
    std::vector<const Json*> positions;
    constexpr std::size_t kMain = static_cast<std::size_t>(-1);
    for (std::size_t k = 0; k < n; ++k) {
        const Json& it = items[k];
        if (it.type() != Json::Type::Object) continue;
        CompletionItem item;
        item.label = std::string(it["label"].asString());
        const std::int64_t kind = it["kind"].asInt(1);
        item.kind = kind >= 1 && kind <= 25 ? static_cast<CompletionKind>(kind) : CompletionKind::Text;
        item.detail = std::string(it["detail"].asString());
        item.documentation = documentationOf(it["documentation"], nullptr);  // the editor shows none
        item.sortText = std::string(it["sortText"].asString());
        item.filterText = std::string(it["filterText"].asString());
        item.snippet = it["insertTextFormat"].asInt(1) == 2;
        const Json& edit = it["textEdit"];
        if (edit.type() == Json::Type::Object) {
            item.insertText = std::string(edit["newText"].asString());
            const Json& range = edit["range"].type() == Json::Type::Object ? edit["range"] : edit["insert"];
            if (sameRevision && range.type() == Json::Type::Object) {
                pending.push_back({out.items.size(), kMain});
                positions.push_back(&range["start"]);
                positions.push_back(&range["end"]);
            }
        } else {
            item.insertText = std::string(it["insertText"].asString());
        }
        if (sameRevision) {
            for (const Json& extra : it["additionalTextEdits"].asArray()) {
                if (extra.type() != Json::Type::Object || extra["range"].type() != Json::Type::Object) continue;
                if (item.additionalEdits.size() >= kMaxAdditionalEdits) {
                    if (truncated) ++*truncated;
                    continue;
                }
                pending.push_back({out.items.size(), item.additionalEdits.size()});
                item.additionalEdits.push_back({{}, std::string(extra["newText"].asString())});
                positions.push_back(&extra["range"]["start"]);
                positions.push_back(&extra["range"]["end"]);
            }
        }
        out.items.push_back(std::move(item));
    }
    const std::vector<TextPosition> at = fromLspPositions(doc, positions, utf8);
    for (std::size_t k = 0; k < pending.size(); ++k) {
        const TextRange r = ordered(at[2 * k], at[2 * k + 1]);
        CompletionItem& item = out.items[pending[k].item];
        if (pending[k].edit == kMain) {
            item.range = r;
        } else {
            item.additionalEdits[pending[k].edit].range = r;
        }
    }
    return out;
}

std::optional<HoverInfo> toHover(const TextDocument& doc, const Json& result, bool utf8, bool sameRevision) {
    if (result.type() != Json::Type::Object) return std::nullopt;
    const Json& contents = result["contents"];
    // The contents as markdown (plaintext MarkupContent is taken as it is).
    std::string markdown;
    bool plain = false;
    const auto marked = [&markdown](const Json& m) {
        if (!markdown.empty()) markdown += "\n";
        if (m.type() == Json::Type::String) {
            markdown += m.asString();
        } else if (m.type() == Json::Type::Object) {
            markdown += "```";
            markdown += m["language"].asString();
            markdown += "\n";
            markdown += m["value"].asString();
            markdown += "\n```";
        }
    };
    if (contents.type() == Json::Type::Object && contents.find("kind")) {
        if (contents["kind"].asString() == "markdown") {
            markdown = std::string(contents["value"].asString());
        } else {
            markdown = std::string(contents["value"].asString());
            plain = true;
        }
    } else if (contents.type() == Json::Type::Array) {
        for (const Json& m : contents.asArray()) marked(m);
    } else {
        marked(contents);
    }
    HoverInfo h;
    if (plain) {
        h.text = std::string(trimmed(markdown));
    } else {
        std::string language;
        bool onlyFence = false;
        h.text = plainOf(markdown, &language, &onlyFence, &h.codeParts);
        if (onlyFence) h.language = std::move(language);
    }
    if (trimmed(h.text).empty()) return std::nullopt;
    const Json& range = result["range"];
    if (sameRevision && range.type() == Json::Type::Object) {
        const std::vector<TextPosition> at = fromLspPositions(doc, {&range["start"], &range["end"]}, utf8);
        h.range = ordered(at[0], at[1]);
    }
    return h;
}

std::optional<SignatureHelpInfo> toSignatureHelp(const Json& result) {
    if (result.type() != Json::Type::Object) return std::nullopt;
    const Json::Array& sigs = result["signatures"].asArray();
    SignatureHelpInfo out;
    std::uint64_t scanned = 0;
    for (const Json& sj : sigs) {
        if (sj.type() != Json::Type::Object) continue;
        SignatureInfo s;
        s.label = std::string(sj["label"].asString());
        s.documentation = documentationOf(sj["documentation"], &s.documentationCode);
        s.parameters = parametersOf(s.label, sj["parameters"].asArray(), scanned);
        out.signatures.push_back(std::move(s));
    }
    g_signatureUnits.fetch_add(scanned, std::memory_order_relaxed);
    if (out.signatures.empty()) return std::nullopt;
    // The active signature (only signatures that were objects count, as converted).
    out.activeSignature = std::min(lspNumber(result["activeSignature"]), out.signatures.size() - 1);
    const Json* own = nullptr;
    std::size_t k = 0;
    for (const Json& sj : sigs) {
        if (sj.type() != Json::Type::Object) continue;
        if (k++ == out.activeSignature) {
            own = sj.find("activeParameter");
            break;
        }
    }
    out.activeParameter = lspNumber(own && !own->isNull() ? *own : result["activeParameter"]);
    return out;
}

std::vector<Location> toLocations(const TextDocument& doc, std::string_view uri, const Json& result, bool utf8) {
    std::vector<const Json*> entries;
    if (result.type() == Json::Type::Object) {
        entries.push_back(&result);
    } else {
        for (const Json& e : result.asArray()) {
            if (entries.size() >= kMaxLocations) break;
            if (e.type() == Json::Type::Object) entries.push_back(&e);
        }
    }
    std::vector<Location> out;
    std::vector<std::size_t> here;  // indices of this document's locations
    std::vector<const Json*> positions;
    for (const Json* e : entries) {
        Location l;
        const Json* range;
        if (e->find("targetUri")) {
            l.uri = std::string((*e)["targetUri"].asString());
            range = (*e)["targetSelectionRange"].type() == Json::Type::Object ? &(*e)["targetSelectionRange"]
                                                                               : &(*e)["targetRange"];
        } else {
            l.uri = std::string((*e)["uri"].asString());
            range = &(*e)["range"];
        }
        if (l.uri.empty()) continue;
        if (sameUri(l.uri, uri)) {
            l.uri = std::string(uri);
            here.push_back(out.size());
            positions.push_back(&(*range)["start"]);
            positions.push_back(&(*range)["end"]);
        } else {
            const Json& s = (*range)["start"];
            const Json& t = (*range)["end"];
            l.range = ordered({lspNumber(s["line"]), lspNumber(s["character"])},
                              {lspNumber(t["line"]), lspNumber(t["character"])});
            l.columns = utf8 ? ColumnUnits::Utf8Bytes : ColumnUnits::Utf16;
        }
        out.push_back(std::move(l));
    }
    const std::vector<TextPosition> at = fromLspPositions(doc, positions, utf8);
    for (std::size_t k = 0; k < here.size(); ++k) out[here[k]].range = ordered(at[2 * k], at[2 * k + 1]);
    return out;
}

std::vector<TextReplace> toEdits(const TextDocument& doc, const Json& result, bool utf8) {
    std::vector<TextReplace> out;
    std::vector<const Json*> positions;
    for (const Json& e : result.asArray()) {
        if (e.type() != Json::Type::Object || e["range"].type() != Json::Type::Object) continue;
        out.push_back({{}, std::string(e["newText"].asString())});
        positions.push_back(&e["range"]["start"]);
        positions.push_back(&e["range"]["end"]);
    }
    const std::vector<TextPosition> at = fromLspPositions(doc, positions, utf8);
    for (std::size_t k = 0; k < out.size(); ++k) out[k].range = ordered(at[2 * k], at[2 * k + 1]);
    return out;
}

std::uint64_t markdownUnitsScanned() { return g_markdownUnits.load(std::memory_order_relaxed); }

std::uint64_t positionUnitsScanned() { return g_positionUnits.load(std::memory_order_relaxed); }

std::uint64_t signatureUnitsScanned() { return g_signatureUnits.load(std::memory_order_relaxed); }

std::string markdownToPlain(std::string_view markdown, std::string* fenceLanguage) {
    return plainOf(markdown, fenceLanguage, nullptr, nullptr);
}

}  // namespace wb::code::detail
