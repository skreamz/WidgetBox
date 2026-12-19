// The code IDE's host language service (see starfall_service.hpp).
#include "starfall_service.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

#include <widgetbox/text_document.hpp>

namespace code_ide {
namespace {

// The project's four languages, by the lexers' LSP ids.
enum class Lang { Cpp, Lua, Python, CSharp, Other };

Lang langOf(std::string_view id) {
    if (id == "cpp") return Lang::Cpp;
    if (id == "lua") return Lang::Lua;
    if (id == "python") return Lang::Python;
    if (id == "csharp") return Lang::CSharp;
    return Lang::Other;
}

// One World member, spelled as each language's binding spells it.
struct Member {
    std::array<std::string_view, 4> names;  // C++, Lua, Python, C#
    std::string_view params, snippetArgs, returns, doc;
};

constexpr std::array<Member, 8> kMembers{{
    {{"spawn", "spawn", "spawn", "Spawn"}, "archetype, at", "${1:archetype}, ${2:at}", "Entity&",
     "Creates an entity of an archetype at a position and returns it."},
    {{"despawn", "despawn", "despawn", "Despawn"}, "id", "${1:id}", "void", "Removes the entity with this id."},
    {{"find", "find", "find", "Find"}, "tag", "${1:tag}", "Entity*", "The first entity with this tag, or null."},
    {{"query", "query", "query", "Query"}, "tag", "${1:tag}", "span<Entity>", "Every entity with this tag."},
    {{"raycast", "raycast", "raycast", "Raycast"}, "from, to", "${1:from}, ${2:to}", "optional<Entity*>",
     "The first entity the segment from-to hits."},
    {{"tick", "tick", "tick", "Tick"}, "dt", "${1:dt}", "void", "Advances the simulation by dt seconds."},
    {{"setGravity", "setGravity", "set_gravity", "SetGravity"}, "g", "${1:g}", "void",
     "Sets the gravity every body falls with."},
    {{"entityCount", "entityCount", "entity_count", "EntityCount"}, "", "", "size_t",
     "How many entities are alive."},
}};

constexpr std::array<std::string_view, 30> kCppWords{
    "auto",     "bool",      "break",    "case",     "class",    "const",   "constexpr", "continue",
    "default",  "else",      "enum",     "float",    "for",      "if",      "int",       "namespace",
    "nullptr",  "private",   "public",   "return",   "static",   "struct",  "switch",    "template",
    "this",     "using",     "void",     "while",    "noexcept", "override"};
constexpr std::array<std::string_view, 20> kLuaWords{
    "and", "break", "do",     "else",  "elseif", "end",   "false",        "for",  "function", "if",
    "in",  "local", "nil",    "not",   "or",     "repeat", "return",      "then", "true",     "while"};
constexpr std::array<std::string_view, 24> kPythonWords{
    "and",    "as",     "class", "def",   "elif",   "else",  "False",  "for",
    "from",   "if",     "import", "in",   "is",     "lambda", "None",  "not",
    "or",     "pass",   "raise",  "return", "True", "try",    "while", "with"};
constexpr std::array<std::string_view, 26> kCSharpWords{
    "bool",     "class",  "const",  "else",    "false",    "float",   "foreach", "if",      "in",
    "int",      "new",    "null",   "private", "public",   "readonly", "record", "return",  "sealed",
    "static",   "string", "this",   "true",    "using",    "var",     "void",    "yield"};
// The project's own types, offered in every language.
constexpr std::array<std::string_view, 8> kProjectTypes{"World", "Entity", "Tag",    "Vec2",
                                                        "Game",  "Config", "Drone",  "Wave"};

std::span<const std::string_view> keywordsOf(Lang l) {
    switch (l) {
    case Lang::Cpp: return kCppWords;
    case Lang::Lua: return kLuaWords;
    case Lang::Python: return kPythonWords;
    case Lang::CSharp: return kCSharpWords;
    case Lang::Other: break;
    }
    return {};
}

// The world object's names and the separators that reach its members, per language.
struct Binding {
    std::array<std::string_view, 2> objects;
    std::string_view separators, lineComment;
};

Binding bindingOf(Lang l) {
    switch (l) {
    case Lang::Cpp: return {{"world_", "world"}, ".", "//"};
    case Lang::Lua: return {{"world", "world"}, ":.", "--"};
    case Lang::Python: return {{"world", "world"}, ".", "#"};
    case Lang::CSharp: return {{"_world", "world"}, ".", "//"};
    case Lang::Other: break;
    }
    return {{"", ""}, "", ""};
}

std::string_view memberName(const Member& m, Lang l) {
    return m.names[static_cast<std::size_t>(l == Lang::Other ? Lang::Cpp : l)];
}

const Member* findMember(std::string_view name, Lang l) {
    for (const Member& m : kMembers)
        if (memberName(m, l) == name) return &m;
    return nullptr;
}

std::string signature(const Member& m, Lang l) {
    return std::string(m.returns) + " World::" + std::string(memberName(m, l)) + "(" + std::string(m.params) + ")";
}

bool isIdent(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           static_cast<unsigned char>(c) >= 0x80;
}

std::size_t wordStart(std::string_view line, std::size_t end) {
    std::size_t b = std::min(end, line.size());
    while (b > 0 && isIdent(line[b - 1])) --b;
    return b;
}

std::size_t wordEnd(std::string_view line, std::size_t begin) {
    std::size_t e = begin;
    while (e < line.size() && isIdent(line[e])) ++e;
    return e;
}

// Whether the word starting at `b` follows the world object and one of its separators.
bool afterWorld(std::string_view line, std::size_t b, const Binding& bind) {
    if (b == 0 || bind.separators.find(line[b - 1]) == std::string_view::npos) return false;
    const std::size_t objEnd = b - 1;
    const std::size_t objBegin = wordStart(line, objEnd);
    const std::string_view obj = line.substr(objBegin, objEnd - objBegin);
    return !obj.empty() && (obj == bind.objects[0] || obj == bind.objects[1]);
}

// A member whose name is close to `name`: one is a prefix of the other (findEntity, find).
const Member* closeMember(std::string_view name, Lang l) {
    for (const Member& m : kMembers) {
        const std::string_view n = memberName(m, l);
        if (name.starts_with(n) || n.starts_with(name)) return &m;
    }
    return nullptr;
}

wb::code::Diagnostic unknownMember(std::size_t line, std::size_t b, std::size_t e, std::string_view name, Lang l) {
    wb::code::Diagnostic d{.range = {{line, b}, {line, e}}, .source = "starfall-api"};
    const std::string quoted = "'" + std::string(name) + "'";
    switch (l) {
    case Lang::Cpp:
        d.severity = wb::code::Severity::Error;
        d.message = "no member named " + quoted + " in 'starfall::World'";
        if (const Member* m = closeMember(name, l))
            d.message += "; did you mean '" + std::string(memberName(*m, l)) + "'?";
        d.code = "no_member";
        break;
    case Lang::CSharp:
        d.severity = wb::code::Severity::Error;
        d.message = "'World' does not contain a definition for " + quoted;
        d.code = "CS1061";
        break;
    default:
        d.severity = wb::code::Severity::Warning;
        d.message = "World has no method " + quoted;
        d.code = "unknown-member";
        break;
    }
    return d;
}

}  // namespace

StarfallService::~StarfallService() { ctx_.cancelTimer(timer_); }

unsigned StarfallService::features() const {
    return wb::code::FeatureCompletion | wb::code::FeatureHover | wb::code::FeatureDiagnostics;
}

void StarfallService::open(const std::shared_ptr<const wb::code::DocumentInfo>& doc, wb::code::DiagnosticSink& sink) {
    doc_ = doc;
    sink_ = &sink;
    changed_ = doc->document->changed.connect([this](const wb::TextChange&) {
        ctx_.cancelTimer(timer_);
        timer_ = ctx_.addTimer(kPublishDelaySeconds, [this] {
            timer_ = wb::TimerId::Invalid;
            publish();
        });
    });
    publish();
}

void StarfallService::close(const wb::code::DocumentInfo&) {
    ctx_.cancelTimer(timer_);
    timer_ = wb::TimerId::Invalid;
    changed_.disconnect();
    sink_ = nullptr;
    doc_.reset();
}

std::string StarfallService::completionTriggers(const wb::code::DocumentInfo& doc) const {
    return std::string(bindingOf(langOf(doc.languageId)).separators);
}

void StarfallService::complete(const wb::code::CompletionRequest& r,
                               wb::code::Reply<wb::code::CompletionResult> reply) {
    const Lang lang = langOf(r.doc->languageId);
    const Binding bind = bindingOf(lang);
    const std::string line = r.doc->document->lineText(r.position.line);
    const std::size_t b = wordStart(line, r.position.column);
    wb::code::CompletionResult result;
    if (afterWorld(line, b, bind)) {
        for (const Member& m : kMembers) {
            const std::string name(memberName(m, lang));
            result.items.push_back({.label = name,
                                    .detail = signature(m, lang),
                                    .documentation = std::string(m.doc),
                                    .insertText = name + "(" + std::string(m.snippetArgs) + ")",
                                    .snippet = true,
                                    .kind = wb::code::CompletionKind::Method});
        }
    } else if (b == 0 || bind.separators.find(line[b - 1]) == std::string::npos) {
        // Not after some other object's separator: the language's keywords and the project's types.
        for (const std::string_view w : keywordsOf(lang))
            result.items.push_back({.label = std::string(w), .kind = wb::code::CompletionKind::Keyword});
        for (const std::string_view t : kProjectTypes)
            result.items.push_back(
                {.label = std::string(t), .detail = "starfall", .kind = wb::code::CompletionKind::Class});
    }
    reply(std::move(result));
}

void StarfallService::hover(const wb::code::Request& r, wb::code::Reply<std::optional<wb::code::HoverInfo>> reply) {
    const Lang lang = langOf(r.doc->languageId);
    const std::string line = r.doc->document->lineText(r.position.line);
    const std::size_t b = wordStart(line, r.position.column);
    const std::size_t e = wordEnd(line, b);
    std::optional<wb::code::HoverInfo> info;
    if (afterWorld(line, b, bindingOf(lang)))
        if (const Member* m = findMember(std::string_view(line).substr(b, e - b), lang))
            info = wb::code::HoverInfo{signature(*m, lang) + "\n" + std::string(m->doc), {},
                                       wb::TextRange{{r.position.line, b}, {r.position.line, e}}};
    reply(std::move(info));
}

// Scans each line outside strings and line comments for <world><separator><name> with an unknown
// name. Block comments are not tracked: enough for the bundled files.
void StarfallService::publish() {
    if (!sink_ || !doc_) return;
    const Lang lang = langOf(doc_->languageId);
    const Binding bind = bindingOf(lang);
    std::vector<wb::code::Diagnostic> found;
    if (lang != Lang::Other) {
        const wb::TextDocument& doc = *doc_->document;
        std::string line;
        for (std::size_t n = 0; n < doc.lineCount(); ++n) {
            doc.lineText(n, line);
            for (std::size_t i = 0; i < line.size(); ++i) {
                const char c = line[i];
                if (c == '"' || c == '\'') {
                    for (++i; i < line.size() && line[i] != c; ++i)
                        if (line[i] == '\\') ++i;
                    continue;
                }
                if (std::string_view(line).substr(i).starts_with(bind.lineComment)) break;
                if (!isIdent(c) || (i > 0 && isIdent(line[i - 1]))) continue;
                const std::size_t objEnd = wordEnd(line, i);
                const std::string_view obj = std::string_view(line).substr(i, objEnd - i);
                if ((obj == bind.objects[0] || obj == bind.objects[1]) && objEnd + 1 < line.size() &&
                    bind.separators.find(line[objEnd]) != std::string_view::npos) {
                    const std::size_t nameBegin = objEnd + 1;
                    const std::size_t nameEnd = wordEnd(line, nameBegin);
                    const std::string_view name = std::string_view(line).substr(nameBegin, nameEnd - nameBegin);
                    if (!name.empty() && !findMember(name, lang))
                        found.push_back(unknownMember(n, nameBegin, nameEnd, name, lang));
                }
                i = objEnd - 1;
            }
        }
    }
    sink_->publish(std::move(found), doc_->document->revision());
}

}  // namespace code_ide
