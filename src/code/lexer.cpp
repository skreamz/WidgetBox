#include "widgetbox/code/lexer.hpp"

#include <deque>
#include <string>
#include <unordered_map>
#include <utility>

#include "lex_scan.hpp"

namespace wb::code {

// The strings live in a deque, so views into them (the map's keys, text()) stay valid as more
// are added.
struct LexContext::Impl {
    std::deque<std::string> strings;
    std::unordered_map<std::string_view, std::uint32_t> ids;
};

LexContext::LexContext() : impl_(std::make_unique<Impl>()) {}
LexContext::~LexContext() = default;
LexContext::LexContext(LexContext&&) noexcept = default;
LexContext& LexContext::operator=(LexContext&&) noexcept = default;

std::uint32_t LexContext::intern(std::string_view s) {
    if (s.size() > kMaxInterned) return 0;
    if (const auto it = impl_->ids.find(s); it != impl_->ids.end()) return it->second;
    const std::string_view stored = impl_->strings.emplace_back(s);
    const auto id = static_cast<std::uint32_t>(impl_->strings.size());
    impl_->ids.emplace(stored, id);
    return id;
}

std::string_view LexContext::text(std::uint32_t id) const {
    if (id == 0 || id > impl_->strings.size()) return {};
    return impl_->strings[id - 1];
}

std::size_t LexContext::size() const { return impl_->strings.size(); }

void LexContext::clear() {
    impl_->ids.clear();  // its keys view the strings: drop them first
    impl_->strings.clear();
}

int Lexer::indentChange(std::string_view line, LexState in, LexContext& ctx) const {
    const LanguageConfig& cfg = config();
    char last = 0;
    int depth = 0;
    bool leading = true;  // no byte but closers seen yet
    const auto code = [&](char c) {
        if (detail::isBlank(static_cast<unsigned char>(c))) return;
        last = c;
        for (const auto& [open, close] : cfg.brackets) {
            if (c == open) {
                ++depth;
                leading = false;
                return;
            }
            if (c == close) {
                // A closer before any other byte dedented the line itself: it does not count again.
                if (depth > 0 || !leading) --depth;
                return;
            }
        }
        leading = false;
    };
    if (const detail::NonCodeClasses nc = detail::nonCodeClasses(*this); nc.any()) {
        // The lexer knows its strings and comments (block comments, a line entered inside one).
        std::vector<TextSpan> spans;
        detail::forEachCodeRun(*this, nc, line, in, ctx, spans, [&](std::size_t b, std::size_t e) {
            for (std::size_t i = b; i < e; ++i) code(line[i]);
        });
    } else {
        std::size_t i = 0;
        while (i < line.size()) {
            const char c = line[i];
            if (!cfg.lineComment.empty() && line.substr(i).starts_with(cfg.lineComment)) break;
            if (cfg.quotes.find(c) != std::string::npos) {
                last = c;
                leading = false;
                i = detail::skipQuoted(line, i);
                continue;
            }
            code(c);
            ++i;
        }
    }
    for (const auto& [open, close] : cfg.brackets)
        if (last == open) return 1;
    return detail::sign(depth);
}

bool Lexer::dedentsLine(std::string_view trimmedLine) const {
    std::size_t i = 0;
    while (i < trimmedLine.size() && detail::isBlank(static_cast<unsigned char>(trimmedLine[i]))) ++i;
    if (i == trimmedLine.size()) return false;
    for (const auto& [open, close] : config().brackets)
        if (trimmedLine[i] == close) return true;
    return false;
}

namespace detail {

std::span<const std::shared_ptr<const Lexer>> builtinLexers() {
    static const std::vector<std::shared_ptr<const Lexer>> lexers{luaLexer(), pythonLexer(), cppLexer(),
                                                                  csharpLexer()};
    return lexers;
}

}  // namespace detail

std::shared_ptr<const Lexer> lexerForName(std::string_view name) {
    // Other names for a built-in lexer's name().
    static constexpr std::pair<std::string_view, std::string_view> kAliases[] = {
        {"c", "cpp"}, {"c++", "cpp"}, {"cs", "csharp"}, {"c#", "csharp"}};
    for (const auto& [alias, canonical] : kAliases)
        if (detail::equalsIgnoreAsciiCase(name, alias)) {
            name = canonical;
            break;
        }
    for (const auto& lexer : detail::builtinLexers())
        if (detail::equalsIgnoreAsciiCase(name, lexer->name())) return lexer;
    return nullptr;
}

std::shared_ptr<const Lexer> lexerForPath(std::string_view path) {
    // The extension of the last path component (either separator), with its '.'.
    const std::size_t slash = path.find_last_of("/\\");
    const std::string_view file = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const std::size_t dot = file.rfind('.');
    if (dot == std::string_view::npos) return nullptr;
    const std::string_view ext = file.substr(dot);
    for (const auto& lexer : detail::builtinLexers())
        for (const std::string_view e : lexer->extensions())
            if (detail::equalsIgnoreAsciiCase(ext, e)) return lexer;
    return nullptr;
}

}  // namespace wb::code
