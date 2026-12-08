#include "core/format.hpp"

#include <charconv>
#include <cmath>
#include <fstream>
#include <optional>
#include <system_error>
#include <utility>

namespace scene_editor {

namespace {

constexpr std::string_view kHeader = "wbscene 1";
const Node kDefaults{};

void appendFloat(std::string& out, float v) {
    char buf[32];
    const auto r = std::to_chars(buf, buf + sizeof buf, v);
    out.append(buf, r.ptr);
}

void appendVec(std::string& out, wb::Vec2 v) {
    appendFloat(out, v.x);
    out += ',';
    appendFloat(out, v.y);
}

// Newlines are written as \n so a node stays on one line; other control bytes are dropped.
void appendString(std::string& out, std::string_view s) {
    out += '"';
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7f) {
            out += c;
        }
    }
    out += '"';
}

// `root`: the scene's root, which always fills the design area, so its geometry is not written.
void writeNode(std::string& out, const Node& n, int depth, bool root = false) {
    out.append(static_cast<std::size_t>(depth) * 2, ' ');
    out += typeName(n.type);
    out += ' ';
    appendString(out, n.name);
    if (n.anchor != kDefaults.anchor && !root) {
        out += " anchor=";
        out += anchorName(n.anchor);
    }
    if (n.offset != kDefaults.offset && !root) {
        out += " offset=";
        appendVec(out, n.offset);
    }
    if (n.size != kDefaults.size && !root) {
        out += " size=";
        appendVec(out, n.size);
    }
    if (n.text != kDefaults.text) {
        out += " text=";
        appendString(out, n.text);
    }
    if (n.value != kDefaults.value) {
        out += " value=";
        appendFloat(out, n.value);
    }
    if (n.checked != kDefaults.checked) out += n.checked ? " checked=true" : " checked=false";
    if (n.enabled != kDefaults.enabled) out += n.enabled ? " enabled=true" : " enabled=false";
    if (n.visible != kDefaults.visible) out += n.visible ? " visible=true" : " visible=false";
    if (n.tag != kDefaults.tag) {
        out += " tag=";
        appendString(out, n.tag);
    }
    out += '\n';
    for (const auto& c : n.children) writeNode(out, *c, depth + 1);
}

using Roots = std::vector<std::unique_ptr<Node>>;

struct Fail {
    std::string message;
};

// A cursor over one node line (after its indentation).
struct Cursor {
    std::string_view s;
    std::size_t pos = 0;

    bool atEnd() const { return pos >= s.size(); }
    void skipSpaces() {
        while (pos < s.size() && s[pos] == ' ') ++pos;
    }
    std::string_view word(std::string_view stops) {
        const std::size_t b = pos;
        while (pos < s.size() && stops.find(s[pos]) == std::string_view::npos) ++pos;
        return s.substr(b, pos - b);
    }
};

std::optional<std::string> readString(Cursor& c, Fail& fail) {
    if (c.atEnd() || c.s[c.pos] != '"') {
        fail.message = "expected a quoted string";
        return std::nullopt;
    }
    ++c.pos;
    std::string out;
    while (!c.atEnd()) {
        const char ch = c.s[c.pos++];
        if (ch == '"') return out;
        if (ch == '\\') {
            if (c.atEnd()) break;
            const char e = c.s[c.pos++];
            if (e == '"' || e == '\\') out += e;
            else if (e == 'n') out += '\n';
            else {
                fail.message = std::string("unknown escape \\") + e;
                return std::nullopt;
            }
        } else {
            out += ch;
        }
    }
    fail.message = "unterminated string";
    return std::nullopt;
}

std::optional<float> parseFloat(std::string_view s) {
    float v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size() || !std::isfinite(v)) return std::nullopt;
    return v;
}

std::optional<wb::Vec2> parseVec(std::string_view s) {
    const std::size_t comma = s.find(',');
    if (comma == std::string_view::npos) return std::nullopt;
    const auto x = parseFloat(s.substr(0, comma));
    const auto y = parseFloat(s.substr(comma + 1));
    if (!x || !y) return std::nullopt;
    return wb::Vec2{*x, *y};
}

std::optional<bool> parseBool(std::string_view s) {
    if (s == "true") return true;
    if (s == "false") return false;
    return std::nullopt;
}

// Parses `Type "name" key=value ...` into a node.
std::expected<std::unique_ptr<Node>, Fail> parseNodeLine(std::string_view body) {
    Cursor c{body};
    Fail fail;
    const std::string_view typeWord = c.word(" ");
    const auto type = parseType(typeWord);
    if (!type) return std::unexpected(Fail{"unknown type '" + std::string(typeWord) + "'"});
    auto node = std::make_unique<Node>();
    node->type = *type;
    c.skipSpaces();
    auto name = readString(c, fail);
    if (!name) return std::unexpected(std::move(fail));
    node->name = std::move(*name);

    unsigned seen = 0;
    for (;;) {
        if (!c.atEnd() && c.s[c.pos] != ' ') return std::unexpected(Fail{"expected a space after the string"});
        c.skipSpaces();
        if (c.atEnd()) break;
        const std::string_view key = c.word("= ");
        if (c.atEnd() || c.s[c.pos] != '=') return std::unexpected(Fail{"expected '=' after key '" + std::string(key) + "'"});
        ++c.pos;
        static constexpr std::string_view keys[] = {"anchor", "offset", "size",    "text",   "value",
                                                    "checked", "enabled", "visible", "tag"};
        unsigned index = 0;
        while (index < std::size(keys) && keys[index] != key) ++index;
        if (index == std::size(keys)) return std::unexpected(Fail{"unknown key '" + std::string(key) + "'"});
        if (seen & (1u << index)) return std::unexpected(Fail{"duplicate key '" + std::string(key) + "'"});
        seen |= 1u << index;
        const bool quoted = !c.atEnd() && c.s[c.pos] == '"';
        const bool wantsString = index == 3 || index == 8;
        if (quoted != wantsString)
            return std::unexpected(Fail{wantsString ? "key '" + std::string(key) + "' needs a quoted string"
                                                    : "key '" + std::string(key) + "' does not take a string"});
        std::string_view raw;
        std::optional<std::string> str;
        if (quoted) {
            str = readString(c, fail);
            if (!str) return std::unexpected(std::move(fail));
        } else {
            raw = c.word(" ");
        }
        switch (index) {
        case 0: {
            const auto a = parseAnchor(raw);
            if (!a) return std::unexpected(Fail{"bad anchor '" + std::string(raw) + "'"});
            node->anchor = *a;
            break;
        }
        case 1:
        case 2: {
            const auto v = parseVec(raw);
            if (!v) return std::unexpected(Fail{"bad vector '" + std::string(raw) + "' (expected x,y)"});
            (index == 1 ? node->offset : node->size) = *v;
            break;
        }
        case 3: node->text = std::move(*str); break;
        case 4: {
            const auto v = parseFloat(raw);
            if (!v) return std::unexpected(Fail{"bad number '" + std::string(raw) + "'"});
            node->value = *v;
            break;
        }
        case 5:
        case 6:
        case 7: {
            const auto b = parseBool(raw);
            if (!b) return std::unexpected(Fail{"bad boolean '" + std::string(raw) + "' (expected true or false)"});
            (index == 5 ? node->checked : index == 6 ? node->enabled : node->visible) = *b;
            break;
        }
        default: node->tag = std::move(*str); break;
        }
    }
    return node;
}

// True when `s` is well-formed UTF-8 (no overlong forms, surrogates or values above U+10FFFF).
bool validUtf8(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size()) {
        const auto b = static_cast<unsigned char>(s[i]);
        if (b < 0x80) {
            ++i;
            continue;
        }
        std::size_t n = 0;
        unsigned cp = 0;
        unsigned min = 0;
        if (b >= 0xC2 && b <= 0xDF) { n = 1; cp = b & 0x1Fu; min = 0x80; }
        else if (b >= 0xE0 && b <= 0xEF) { n = 2; cp = b & 0x0Fu; min = 0x800; }
        else if (b >= 0xF0 && b <= 0xF4) { n = 3; cp = b & 0x07u; min = 0x10000; }
        else return false;
        if (i + n >= s.size()) return false;
        for (std::size_t k = 1; k <= n; ++k) {
            const auto c = static_cast<unsigned char>(s[i + k]);
            if ((c & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (c & 0x3Fu);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += n + 1;
    }
    return true;
}

// `rootLine` receives the line of the first depth-0 node.
std::expected<Roots, FormatError> parse(std::string_view text, bool singleRoot, int* rootLine = nullptr) {
    Roots roots;
    std::vector<Node*> path;  // the open node at each depth
    int line = 0;
    bool sawHeader = false;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view ln = text.substr(pos, end - pos);
        const bool last = end == text.size();
        pos = end + 1;
        ++line;
        if (last && ln.empty()) {
            if (line == 1) return std::unexpected(FormatError{1, "missing 'wbscene 1' header"});
            break;
        }
        if (!ln.empty() && ln.back() == '\r') ln.remove_suffix(1);
        for (const char ch : ln)
            if (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7f)
                return std::unexpected(FormatError{line, "control or non-text byte in the file"});
        if (!validUtf8(ln)) return std::unexpected(FormatError{line, "invalid UTF-8 in the file"});
        if (!sawHeader) {
            if (ln.starts_with("wbscene ") && ln != kHeader)
                return std::unexpected(FormatError{line, "unsupported version '" + std::string(ln.substr(8)) + "'"});
            if (ln != kHeader) return std::unexpected(FormatError{line, "missing 'wbscene 1' header"});
            sawHeader = true;
            continue;
        }
        if (ln.empty()) continue;
        std::size_t spaces = 0;
        while (spaces < ln.size() && ln[spaces] == ' ') ++spaces;
        if (spaces % 2 != 0) return std::unexpected(FormatError{line, "indentation must be a multiple of two spaces"});
        if (spaces == ln.size()) continue;
        const std::size_t depth = spaces / 2;
        if (depth > path.size())
            return std::unexpected(FormatError{line, "indented more than one level below its parent"});
        auto node = parseNodeLine(ln.substr(spaces));
        if (!node) return std::unexpected(FormatError{line, std::move(node.error().message)});
        path.resize(depth);
        Node* raw = node->get();
        if (depth == 0) {
            if (singleRoot && !roots.empty()) return std::unexpected(FormatError{line, "a scene has one root"});
            if (roots.empty() && rootLine) *rootLine = line;
            roots.push_back(std::move(*node));
        } else {
            if (path.back()->type != NodeType::Panel) return std::unexpected(FormatError{line, "only a Panel has children"});
            raw->parent = path.back();
            path.back()->children.push_back(std::move(*node));
        }
        path.push_back(raw);
    }
    if (!sawHeader) return std::unexpected(FormatError{1, "missing 'wbscene 1' header"});
    return roots;
}

}  // namespace

std::string writeScene(const Scene& scene) {
    std::string out(kHeader);
    out += '\n';
    writeNode(out, scene.root(), 0, true);
    return out;
}

std::string writeNodes(std::span<const Node* const> nodes) {
    std::string out(kHeader);
    out += '\n';
    for (const Node* n : nodes) writeNode(out, *n, 0);
    return out;
}

std::expected<Scene, FormatError> readScene(std::string_view text) {
    int rootLine = 1;
    auto roots = parse(text, true, &rootLine);
    if (!roots) return std::unexpected(std::move(roots.error()));
    if (roots->empty()) return std::unexpected(FormatError{1, "the file has no root node"});
    Node& file = *roots->front();
    if (file.type != NodeType::Panel) return std::unexpected(FormatError{rootLine, "the root must be a Panel"});
    Scene scene;
    Node& root = scene.root();
    // The root keeps the new scene's geometry (Stretch, no insets): it always fills the design
    // area, whatever the file says.
    root.name = std::move(file.name);
    root.text = std::move(file.text);
    root.value = file.value;
    root.checked = file.checked;
    root.enabled = file.enabled;
    root.visible = file.visible;
    root.tag = std::move(file.tag);
    for (auto& c : file.children) scene.insert(root, root.children.size(), std::move(c));
    return scene;
}

std::expected<std::vector<std::unique_ptr<Node>>, FormatError> readNodes(std::string_view text) {
    return parse(text, false);
}

std::filesystem::path filePath(std::string_view utf8Path) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8Path.data()), utf8Path.size()));
}

bool writeFileBytes(std::string_view utf8Path, std::string_view bytes) {
    std::ofstream out(filePath(utf8Path), std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    return static_cast<bool>(out);
}

}  // namespace scene_editor
