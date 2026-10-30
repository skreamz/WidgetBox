#pragma once
// The editor shell's Script panel service (Layer 2f-1), in a header of its own so main.cpp stays
// about the shell. Included by main.cpp only when widgetbox::code is built (WB_HAVE_CODE).

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <widgetbox/code.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/signal.hpp>
#include <widgetbox/text_document.hpp>

namespace editor_shell {

// The Script panel's host language service (Layer 2f-1): what the game's scripts may call on the
// Engine table, offered through widgetbox::code's LanguageService interface. It answers at once
// (from inside each request) and works on the Lua text itself: no parser, so it reads one line
// around the position (and, for go-to-definition, the line declaring the Engine table).
//
// - Completion: after "Engine." (also on its trigger character '.'), the members as snippets
//   ("spawn(${1:name}, ${2:x}, ${3:y})": Enter selects the first argument, Tab the next).
// - Hover: the member's signature and what it does.
// - Signature help: inside an Engine member's call, its signature with the argument the caret is
//   in.
// - Go-to-definition: Engine.<member> (or Engine) to its name in the script's own
//   "local Engine = { ... }" line.
// - Diagnostics: a Warning "unknown Engine member" on every Engine.<name> not in the list (outside
//   strings and comments), published when the document opens and again 0.3 s after the last edit
//   (a Context timer).
class EngineApiService final : public wb::code::LanguageService {
public:
    struct Member {
        std::string_view name, params, snippet, doc;
    };
    static constexpr std::array<Member, 4> kMembers{{
        {"spawn", "name, x, y", "spawn(${1:name}, ${2:x}, ${3:y})", "Spawns a named entity at x, y."},
        {"destroy", "entity", "destroy(${1:entity})", "Destroys an entity."},
        {"find", "name", "find(${1:name})", "The entity with this name, or nil."},
        {"log", "message", "log(${1:message})", "Writes a line to the Console."},
    }};
    static constexpr double kPublishDelaySeconds = 0.3;

    explicit EngineApiService(wb::Context& ctx) : ctx_(ctx) {}
    ~EngineApiService() override { ctx_.cancelTimer(timer_); }

    std::string_view name() const override { return "engine-api"; }
    unsigned features() const override {
        return wb::code::FeatureCompletion | wb::code::FeatureHover | wb::code::FeatureSignatureHelp |
               wb::code::FeatureDefinition | wb::code::FeatureDiagnostics;
    }
    void open(const std::shared_ptr<const wb::code::DocumentInfo>& doc, wb::code::DiagnosticSink& sink) override {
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
    void close(const wb::code::DocumentInfo&) override {
        ctx_.cancelTimer(timer_);
        timer_ = wb::TimerId::Invalid;
        changed_.disconnect();
        sink_ = nullptr;
        doc_.reset();
    }
    std::string completionTriggers(const wb::code::DocumentInfo&) const override { return "."; }

    void complete(const wb::code::CompletionRequest& r, wb::code::Reply<wb::code::CompletionResult> reply) override {
        wb::code::CompletionResult result;
        const std::string line = r.doc->document->lineText(r.position.line);
        const std::size_t end = std::min(r.position.column, line.size());
        if (afterEngineDot(line, wordStart(line, end)))
            for (const Member& m : kMembers)
                result.items.push_back({.label = std::string(m.name),
                                        .detail = signature(m),
                                        .documentation = std::string(m.doc),
                                        .insertText = std::string(m.snippet),
                                        .snippet = true,
                                        .kind = wb::code::CompletionKind::Function});
        reply(std::move(result));
    }
    void hover(const wb::code::Request& r, wb::code::Reply<std::optional<wb::code::HoverInfo>> reply) override {
        const std::string line = r.doc->document->lineText(r.position.line);
        const auto [b, e] = wordAround(line, r.position.column);
        std::optional<wb::code::HoverInfo> info;
        if (const Member* m = afterEngineDot(line, b) ? member(std::string_view(line).substr(b, e - b)) : nullptr)
            info = wb::code::HoverInfo{signature(*m) + "\n" + std::string(m->doc), {},
                                       wb::TextRange{{r.position.line, b}, {r.position.line, e}}};
        reply(std::move(info));
    }
    void signatureHelp(const wb::code::Request& r,
                       wb::code::Reply<std::optional<wb::code::SignatureHelpInfo>> reply) override {
        const std::string line = r.doc->document->lineText(r.position.line);
        std::optional<wb::code::SignatureHelpInfo> help;
        // The innermost call still open at the caret (strings skipped), and its commas.
        std::vector<std::pair<std::size_t, std::size_t>> calls;  // '(' position, commas
        const std::size_t end = std::min(r.position.column, line.size());
        for (std::size_t i = 0; i < end; ++i) {
            const char c = line[i];
            if (c == '"' || c == '\'') {
                for (++i; i < end && line[i] != c; ++i)
                    if (line[i] == '\\') ++i;
            } else if (c == '-' && i + 1 < end && line[i + 1] == '-') {
                break;
            } else if (c == '(') {
                calls.push_back({i, 0});
            } else if (c == ')' && !calls.empty()) {
                calls.pop_back();
            } else if (c == ',' && !calls.empty()) {
                ++calls.back().second;
            }
        }
        if (!calls.empty()) {
            const std::size_t open = calls.back().first;
            const std::size_t b = wordStart(line, open);
            if (const Member* m = afterEngineDot(line, b) ? member(std::string_view(line).substr(b, open - b)) : nullptr) {
                wb::code::SignatureInfo sig{.label = signature(*m), .documentation = std::string(m->doc)};
                // Each parameter's byte range in the label.
                std::size_t at = sig.label.find('(') + 1;
                for (;;) {
                    const std::size_t comma = sig.label.find(", ", at);
                    const std::size_t stop = comma == std::string::npos ? sig.label.size() - 1 : comma;
                    sig.parameters.push_back({at, stop, {}});
                    if (comma == std::string::npos) break;
                    at = comma + 2;
                }
                help = wb::code::SignatureHelpInfo{{std::move(sig)}, 0, calls.back().second};
            }
        }
        reply(std::move(help));
    }
    void definition(const wb::code::Request& r, wb::code::Reply<std::vector<wb::code::Location>> reply) override {
        const wb::TextDocument& doc = *r.doc->document;
        const std::string line = doc.lineText(r.position.line);
        const auto [b, e] = wordAround(line, r.position.column);
        const std::string_view word = std::string_view(line).substr(b, e - b);
        std::vector<wb::code::Location> found;
        const bool table = word == "Engine";
        if (table || (afterEngineDot(line, b) && member(word))) {
            // The script's own "local Engine = { ... }" line, and the name in it.
            std::string text;
            for (std::size_t l = 0; l < doc.lineCount() && found.empty(); ++l) {
                doc.lineText(l, text);
                const std::size_t decl = text.find("local Engine");
                if (decl == std::string::npos) continue;
                const std::size_t at = table ? decl + 6 : findWord(text, word, text.find('{', decl));
                if (at != std::string::npos)
                    found.push_back({r.doc->uri, {{l, at}, {l, at + word.size()}}});
            }
        }
        reply(std::move(found));
    }

private:
    static bool isIdent(char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    }
    static std::size_t wordStart(std::string_view line, std::size_t end) {
        while (end > 0 && isIdent(line[end - 1])) --end;
        return end;
    }
    static std::pair<std::size_t, std::size_t> wordAround(std::string_view line, std::size_t at) {
        at = std::min(at, line.size());
        std::size_t e = at;
        while (e < line.size() && isIdent(line[e])) ++e;
        return {wordStart(line, at), e};
    }
    // Whether the word starting at `b` follows "Engine." (and Engine is a whole word).
    static bool afterEngineDot(std::string_view line, std::size_t b) {
        constexpr std::string_view kPrefix = "Engine.";
        return b >= kPrefix.size() && line.substr(b - kPrefix.size(), kPrefix.size()) == kPrefix &&
               (b == kPrefix.size() || !isIdent(line[b - kPrefix.size() - 1]));
    }
    // `word` as a whole word in `line` from `from` (npos when absent).
    static std::size_t findWord(std::string_view line, std::string_view word, std::size_t from) {
        for (std::size_t at = line.find(word, from); at != std::string_view::npos; at = line.find(word, at + 1))
            if ((at == 0 || !isIdent(line[at - 1])) &&
                (at + word.size() == line.size() || !isIdent(line[at + word.size()])))
                return at;
        return std::string_view::npos;
    }
    static const Member* member(std::string_view name) {
        for (const Member& m : kMembers)
            if (m.name == name) return &m;
        return nullptr;
    }
    static std::string signature(const Member& m) {
        return "Engine." + std::string(m.name) + "(" + std::string(m.params) + ")";
    }

    // Every Engine.<name> outside strings and comments whose name is not a member.
    void publish() {
        if (!sink_ || !doc_) return;
        const wb::TextDocument& doc = *doc_->document;
        std::vector<wb::code::Diagnostic> out;
        std::string line;
        for (std::size_t l = 0; l < doc.lineCount(); ++l) {
            doc.lineText(l, line);
            for (std::size_t i = 0; i < line.size(); ++i) {
                const char c = line[i];
                if (c == '"' || c == '\'') {
                    for (++i; i < line.size() && line[i] != c; ++i)
                        if (line[i] == '\\') ++i;
                    continue;
                }
                if (c == '-' && i + 1 < line.size() && line[i + 1] == '-') break;
                if (!isIdent(c) || (i > 0 && isIdent(line[i - 1]))) continue;
                std::size_t e = i;
                while (e < line.size() && isIdent(line[e])) ++e;
                if (std::string_view(line).substr(i, e - i) == "Engine" && e < line.size() && line[e] == '.') {
                    std::size_t m = e + 1;
                    while (m < line.size() && isIdent(line[m])) ++m;
                    if (m > e + 1 && !member(std::string_view(line).substr(e + 1, m - e - 1)))
                        out.push_back({.range = {{l, e + 1}, {l, m}},
                                       .severity = wb::code::Severity::Warning,
                                       .message = "unknown Engine member",
                                       .source = "engine-api"});
                    e = m;
                }
                i = e - 1;
            }
        }
        sink_->publish(std::move(out), doc.revision());
    }

    wb::Context& ctx_;
    std::shared_ptr<const wb::code::DocumentInfo> doc_;
    wb::code::DiagnosticSink* sink_ = nullptr;
    wb::ScopedConnection changed_;
    wb::TimerId timer_ = wb::TimerId::Invalid;
};

}  // namespace editor_shell
