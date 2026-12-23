// The .wbtheme parser: a byte lexer and a recursive-descent parser over its tokens.
//
// Locale-free by construction: bytes are classified with explicit ASCII ranges (no <cctype>),
// and numbers are converted by integer accumulation of their digits followed by one division
// by an exact power of ten, so "0.12" is the float literal 0.12f and "70%" is
// float(70) / 100.0f, under any C locale.
//
// Robustness: every loop consumes a token or stops at the end token; recursion is bounded by
// the import depth (16) and the colour-function nesting limit; inlining is capped at
// kMaxImports files; diagnostics stop at kMaxDiagnostics (an Error is always kept); a parse
// holds at most kMaxAnimations @animation blocks and kMaxAnimationKeys keys, each animation at
// most kMaxKeyframes distinct offsets and kMaxAnimatedProperties properties, and a keyframe
// list names at most kMaxKeyframes offsets (Errors past them), so each declaration writes at
// most kMaxKeyframes values. Parsing runs no user code:
// animations are plain data, shared by the rules that name them and stored with setAnimation.

#include "widgetbox/theme_file.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "animation_detail.hpp"
#include "number_detail.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/easing.hpp"
#include "widgetbox/path.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

namespace detail {
namespace {
// Relaxed: a count for tests (themes may be parsed on several threads).
std::atomic<std::uint64_t> keyWrites{0};
}  // namespace
// Keyframe values written into @animation drafts (each new or replaced value, and each
// fromCurrent key added): the work the key budget bounds. Declared by the tests.
std::uint64_t themeAnimationKeyWrites();
std::uint64_t themeAnimationKeyWrites() { return keyWrites.load(std::memory_order_relaxed); }
}  // namespace detail

namespace {

constexpr std::size_t kMaxDiagnostics = 50;
constexpr std::size_t kMaxImportDepth = 16;
constexpr int kMaxImports = 256;
constexpr int kMaxFunctionNesting = 32;
constexpr int kMaxAnimations = 1024;
constexpr std::size_t kMaxKeyframes = 256;
constexpr std::size_t kMaxAnimatedProperties = 64;
// Keys in all the animations of one parse (imports included): with it, memory stays linear in
// the source although a keyframe list writes each declaration to many keyframes.
constexpr std::size_t kMaxAnimationKeys = 65536;
// A keyframe property shader-param-<n> animates the custom shader's param n (0 to 15).
constexpr std::string_view kShaderParamPrefix = "shader-param-";
// Skin bounds (skin.hpp's sanitize), applied before narrowing to SkinFrames' 16-bit fields.
constexpr float kMaxFrameCount = 1024;
constexpr float kMaxFrameColumns = 1024;
constexpr float kMaxFrameGap = 4096;
constexpr float kMaxRegion = 16384;  // an image() or texture() region value
constexpr float kMaxDensity = 16;    // sanitize's density cap

using Severity = ThemeDiagnostic::Severity;

// ---- Byte classes: explicit ASCII ranges only.

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isAlpha(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool isIdentStart(char c) { return isAlpha(c) || c == '_'; }
bool isIdentChar(char c) { return isIdentStart(c) || isDigit(c) || c == '-'; }
bool isSeparator(char c) { return c == '/' || c == '\\'; }

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string hexByte(unsigned char b) {
    const char* digits = "0123456789ABCDEF";
    return std::string("0x") + digits[b >> 4] + digits[b & 15];
}

// Text quoted from the source in a diagnostic, cut to kMaxQuoted bytes (plus "..."): a theme
// can name a file that is not a theme, and its diagnostics should not reproduce much of it.
constexpr std::size_t kMaxQuoted = 64;
std::string clip(std::string_view s) {
    if (s.size() <= kMaxQuoted) return std::string(s);
    std::size_t n = kMaxQuoted;
    // Never split a UTF-8 sequence.
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0u) == 0x80u) --n;
    return std::string(s.substr(0, n)) + "...";
}

std::string normalisePath(std::string_view p);

// What a caught exception says.
std::string describe(const std::exception_ptr& e) {
    try {
        std::rethrow_exception(e);
    } catch (const std::exception& x) {
        return x.what();
    } catch (...) {
        return "an exception that is not a std::exception";
    }
}

// The offset of the first byte that does not start a valid UTF-8 sequence; npos when s is valid.
std::size_t invalidUtf8At(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size()) {
        auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            ++i;
            continue;
        }
        std::size_t len = 0;
        std::uint32_t cp = 0;
        if (c >= 0xC2 && c <= 0xDF) {
            len = 2;
            cp = c & 0x1Fu;
        } else if (c >= 0xE0 && c <= 0xEF) {
            len = 3;
            cp = c & 0x0Fu;
        } else if (c >= 0xF0 && c <= 0xF4) {
            len = 4;
            cp = c & 0x07u;
        } else {
            return i;
        }
        if (s.size() - i < len) return i;
        for (std::size_t k = 1; k < len; ++k) {
            auto cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0u) != 0x80u) return i;
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        if (len == 3 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return i;
        if (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) return i;
        i += len;
    }
    return std::string_view::npos;
}

// ---- Numbers.

// ---- Lexer.

enum class Tok {
    Ident, Number, Percent, Hash, String, At, Ref,
    LBrace, RBrace, LParen, RParen, Comma, Semicolon, Colon, DoubleColon, Dot, Star,
    Density, Invalid, End
};

struct Token {
    Tok kind = Tok::End;
    // Ident/At/Ref: the name without its sigil. Hash: the digits. String: the unescaped
    // contents. Invalid: the diagnostic message.
    std::string text;
    float number = 0;  // Number and Density; Percent already divided by 100
    int line = 1, column = 1;
    bool spaceBefore = false;
};

class Lexer {
public:
    explicit Lexer(std::string_view src) : s_(src) {
        if (s_.size() >= 3 && static_cast<unsigned char>(s_[0]) == 0xEF &&
            static_cast<unsigned char>(s_[1]) == 0xBB && static_cast<unsigned char>(s_[2]) == 0xBF) {
            i_ = 3;
            lineStart_ = 3;
        }
    }

    std::vector<Token> run() {
        std::vector<Token> out;
        while (true) {
            bool space = skipSpaceAndComments(out);
            if (stopped_) break;
            Token t = start(space);
            if (i_ >= s_.size()) break;
            lexOne(t);
            out.push_back(std::move(t));
        }
        Token end = start(false);
        end.kind = Tok::End;
        out.push_back(std::move(end));
        return out;
    }

private:
    char at(std::size_t k) const { return k < s_.size() ? s_[k] : '\0'; }
    bool more(std::size_t k) const { return k < s_.size(); }

    Token start(bool space) const {
        Token t;
        t.line = line_;
        t.column = static_cast<int>(i_ - lineStart_) + 1;
        t.spaceBefore = space;
        return t;
    }

    void newline() {
        ++line_;
        lineStart_ = i_ + 1;
    }

    // Returns whether anything was skipped. An unterminated block comment becomes an Invalid
    // token and stops the lexer.
    bool skipSpaceAndComments(std::vector<Token>& out) {
        bool skipped = false;
        while (more(i_)) {
            char c = s_[i_];
            if (c == '\n') {
                newline();
                ++i_;
            } else if (c == ' ' || c == '\t' || c == '\r') {
                ++i_;
            } else if (c == '/' && at(i_ + 1) == '*') {
                Token t = start(skipped);
                i_ += 2;
                while (more(i_) && !(s_[i_] == '*' && at(i_ + 1) == '/')) {
                    if (s_[i_] == '\n') newline();
                    ++i_;
                }
                if (!more(i_)) {
                    t.kind = Tok::Invalid;
                    t.text = "unterminated comment";
                    out.push_back(std::move(t));
                    stopped_ = true;
                    return skipped;
                }
                i_ += 2;
            } else if (c == '/' && at(i_ + 1) == '/') {
                while (more(i_) && s_[i_] != '\n') ++i_;
            } else {
                break;
            }
            skipped = true;
        }
        return skipped;
    }

    void invalid(Token& t, std::string message) {
        t.kind = Tok::Invalid;
        t.text = std::move(message);
    }

    std::string ident() {
        std::size_t b = i_;
        while (more(i_) && isIdentChar(s_[i_])) ++i_;
        return std::string(s_.substr(b, i_ - b));
    }

    void lexOne(Token& t) {
        const char c = s_[i_];
        if (isIdentStart(c)) {
            t.kind = Tok::Ident;
            t.text = ident();
        } else if (isDigit(c) || (c == '-' && isDigit(at(i_ + 1)))) {
            lexNumber(t);
        } else if (c == '#') {
            ++i_;
            std::size_t b = i_;
            while (more(i_) && (isAlpha(s_[i_]) || isDigit(s_[i_]))) ++i_;
            t.kind = Tok::Hash;
            t.text = std::string(s_.substr(b, i_ - b));
        } else if (c == '"') {
            lexString(t);
        } else if (c == '@' || c == '$') {
            ++i_;
            if (isIdentStart(at(i_))) {
                t.kind = c == '@' ? Tok::At : Tok::Ref;
                t.text = ident();
            } else {
                invalid(t, std::string("expected a name after '") + c + "'");
            }
        } else if (c == ':' && at(i_ + 1) == ':') {
            i_ += 2;
            t.kind = Tok::DoubleColon;
        } else if (const Tok p = punct(c); p != Tok::Invalid) {
            ++i_;
            t.kind = p;
        } else if (static_cast<unsigned char>(c) >= 0x80) {
            while (more(i_) && static_cast<unsigned char>(s_[i_]) >= 0x80) ++i_;
            invalid(t, "unexpected non-ASCII text outside a string");
        } else {
            ++i_;
            if (c > ' ' && c < 0x7F)
                invalid(t, std::string("unexpected character '") + c + "'");
            else
                invalid(t, "unexpected byte " + hexByte(static_cast<unsigned char>(c)));
        }
    }

    static Tok punct(char c) {
        switch (c) {
            case '{': return Tok::LBrace;
            case '}': return Tok::RBrace;
            case '(': return Tok::LParen;
            case ')': return Tok::RParen;
            case ',': return Tok::Comma;
            case ';': return Tok::Semicolon;
            case ':': return Tok::Colon;
            case '.': return Tok::Dot;
            case '*': return Tok::Star;
            default: return Tok::Invalid;
        }
    }

    void lexNumber(Token& t) {
        const bool negative = s_[i_] == '-';
        if (negative) ++i_;
        std::size_t b = i_;
        while (more(i_) && isDigit(s_[i_])) ++i_;
        std::string_view intDigits = s_.substr(b, i_ - b);
        std::string_view fracDigits;
        if (at(i_) == '.' && isDigit(at(i_ + 1))) {
            b = ++i_;
            while (more(i_) && isDigit(s_[i_])) ++i_;
            fracDigits = s_.substr(b, i_ - b);
        }
        const bool percent = at(i_) == '%';
        if (percent) ++i_;
        // The one unit: x, a density (2x).
        const bool density = !percent && at(i_) == 'x' && !isIdentChar(at(i_ + 1));
        if (density) ++i_;
        if (isIdentStart(at(i_))) {
            while (more(i_) && isIdentChar(s_[i_])) ++i_;
            invalid(t, "numbers take no units");
            return;
        }
        auto v = detail::decimalToFloat(negative, intDigits, fracDigits, percent ? 2 : 0);
        if (!v) {
            invalid(t, "number has too many digits");
            return;
        }
        t.kind = percent ? Tok::Percent : density ? Tok::Density : Tok::Number;
        t.number = *v;
    }

    // "..." with the escapes \" and \\. Stops at a line break (unterminated, reported where
    // the string starts). Any other problem is reported at its first bad byte.
    void lexString(Token& t) {
        const std::size_t open = i_;
        ++i_;
        std::string value;
        std::string problem;
        std::size_t problemAt = 0;
        while (true) {
            if (!more(i_) || s_[i_] == '\n') {
                invalid(t, "unterminated string");
                return;
            }
            char c = s_[i_];
            if (c == '"') {
                ++i_;
                break;
            }
            if (c == '\\') {
                char e = at(i_ + 1);
                if (e == '"' || e == '\\') {
                    value += e;
                    i_ += 2;
                    continue;
                }
                if (problem.empty()) {
                    problem = "unknown escape in a string (only \\\" and \\\\ are allowed)";
                    problemAt = i_;
                }
                ++i_;
                continue;
            }
            if (static_cast<unsigned char>(c) < 0x20 && c != '\t' && problem.empty()) {
                problem = "control character " + hexByte(static_cast<unsigned char>(c)) + " in a string";
                problemAt = i_;
            }
            value += c;
            ++i_;
        }
        if (problem.empty()) {
            // The escapes are ASCII, so the raw text is invalid UTF-8 exactly where the value is.
            const std::size_t raw = open + 1;
            if (const std::size_t bad = invalidUtf8At(s_.substr(raw, i_ - 1 - raw)); bad != std::string_view::npos) {
                problem = "invalid UTF-8 in a string";
                problemAt = raw + bad;
            }
        }
        if (!problem.empty()) {
            // A string never spans lines, so only the column moves.
            t.column = static_cast<int>(problemAt - lineStart_) + 1;
            invalid(t, std::move(problem));
            return;
        }
        t.kind = Tok::String;
        t.text = std::move(value);
    }

    std::string_view s_;
    std::size_t i_ = 0, lineStart_ = 0;
    int line_ = 1;
    bool stopped_ = false;
};

// ---- Values.

enum class Kind { Number, Percent, Color, String, Ident, Shadow, RelativeMix };

struct Value {
    Kind kind = Kind::Number;
    float number = 0;
    Color color{};
    std::string text{};
    Shadow shadow{};
    ColorMix mix{};
};

Value numberValue(float n) { return {.kind = Kind::Number, .number = n}; }
Value colorValue(Color c) { return {.kind = Kind::Color, .color = c}; }

// ---- Known tokens.

using Palette = decltype(ThemeTokens::palette);

struct KnownColor { std::string_view name; Color Palette::*member; };
constexpr KnownColor kKnownColors[] = {
    {"background", &Palette::background}, {"surface", &Palette::surface},
    {"surface-raised", &Palette::surfaceRaised}, {"primary", &Palette::primary},
    {"on-primary", &Palette::onPrimary}, {"text", &Palette::text},
    {"text-muted", &Palette::textMuted}, {"border", &Palette::border},
    {"focus-ring", &Palette::focusRing}, {"danger", &Palette::danger},
    {"success", &Palette::success}, {"warning", &Palette::warning}, {"scrim", &Palette::scrim},
};

struct KnownNumber { std::string_view name; float ThemeTokens::*member; };
constexpr KnownNumber kKnownNumbers[] = {
    {"radius-sm", &ThemeTokens::radiusSm}, {"radius-md", &ThemeTokens::radiusMd},
    {"radius-lg", &ThemeTokens::radiusLg}, {"spacing-unit", &ThemeTokens::spacingUnit},
    {"border-width", &ThemeTokens::borderWidth}, {"font-size", &ThemeTokens::fontSize},
    {"transition", &ThemeTokens::transitionSeconds},
    {"control-pad-x", &ThemeTokens::controlPadX}, {"control-pad-y", &ThemeTokens::controlPadY},
    {"item-pad-x", &ThemeTokens::itemPadX}, {"item-pad-y", &ThemeTokens::itemPadY},
    {"panel-pad", &ThemeTokens::panelPad},
};

struct KnownShadow { std::string_view name; Shadow ThemeTokens::*member; };
constexpr KnownShadow kKnownShadows[] = {
    {"elevation-1", &ThemeTokens::elevation1}, {"elevation-2", &ThemeTokens::elevation2},
};

const char* kindName(Kind k) {
    switch (k) {
        case Kind::Number: return "a number";
        case Kind::Percent: return "a percentage";
        case Kind::Color: return "a colour";
        case Kind::String: return "a string";
        case Kind::Ident: return "a name";
        case Kind::Shadow: return "a shadow (x y blur colour)";
        case Kind::RelativeMix: return "a relative mix";
    }
    return "a value";
}

bool isReservedColorName(std::string_view n) {
    return n == "white" || n == "black" || n == "transparent";
}

std::optional<WidgetState> stateBit(std::string_view n) {
    if (n == "hover") return WidgetState::Hovered;
    if (n == "pressed") return WidgetState::Pressed;
    if (n == "focus") return WidgetState::Focused;
    if (n == "disabled") return WidgetState::Disabled;
    if (n == "checked") return WidgetState::Checked;
    if (n == "readonly") return WidgetState::ReadOnly;
    if (n == "invalid") return WidgetState::Invalid;
    return std::nullopt;
}

std::optional<Color> parseHex(std::string_view h) {
    for (char c : h)
        if (hexValue(c) < 0) return std::nullopt;
    auto nib = [&](std::size_t k) { return static_cast<std::uint8_t>(hexValue(h[k]) * 17); };
    auto byte = [&](std::size_t k) {
        return static_cast<std::uint8_t>(hexValue(h[k]) * 16 + hexValue(h[k + 1]));
    };
    switch (h.size()) {
        case 3: return Color{nib(0), nib(1), nib(2), 255};
        case 4: return Color{nib(0), nib(1), nib(2), nib(3)};
        case 6: return Color{byte(0), byte(2), byte(4), 255};
        case 8: return Color{byte(0), byte(2), byte(4), byte(6)};
        default: return std::nullopt;
    }
}

// The easing names of the theme grammar (cubic-bezier(...) is parsed separately). The CSS
// keywords are CSS's own curves.
std::optional<Easing> easingNamed(std::string_view n) {
    struct Named { std::string_view name; Ease ease; };
    static constexpr Named kNamed[] = {
        {"linear", Ease::Linear}, {"smoothstep", Ease::Smoothstep}, {"in-quad", Ease::InQuad},
        {"out-quad", Ease::OutQuad}, {"in-out-quad", Ease::InOutQuad}, {"in-cubic", Ease::InCubic},
        {"out-cubic", Ease::OutCubic}, {"in-out-cubic", Ease::InOutCubic}, {"in-back", Ease::InBack},
        {"out-back", Ease::OutBack}, {"in-out-back", Ease::InOutBack}, {"out-elastic", Ease::OutElastic},
        {"out-bounce", Ease::OutBounce},
    };
    for (const auto& e : kNamed)
        if (e.name == n) return Easing{e.ease};
    if (n == "ease") return Easing::cubicBezier(0.25f, 0.1f, 0.25f, 1);
    if (n == "ease-in") return Easing::cubicBezier(0.42f, 0, 1, 1);
    if (n == "ease-out") return Easing::cubicBezier(0, 0, 0.58f, 1);
    if (n == "ease-in-out") return Easing::cubicBezier(0.42f, 0, 0.58f, 1);
    return std::nullopt;
}

// ---- @animation blocks while they are parsed.

// One animated property: a track. `custom` names a host property (x-<name>).
struct AnimatedProperty {
    AnimProperty property = AnimProperty::Opacity;
    std::string custom{};
    friend bool operator==(const AnimatedProperty&, const AnimatedProperty&) = default;
};

// One property's value in one keyframe.
struct KeyValue {
    std::size_t property = 0;  // index into AnimationDraft::properties
    float value = 0;
    Color color{};
    bool ofSize = false;
};

// Every block naming one offset merges into one keyframe; a later value of a property replaces
// the earlier one.
struct Keyframe {
    float at = 0;
    std::optional<Easing> ease{};
    std::vector<KeyValue> values{};
};

struct AnimationDraft {
    std::vector<AnimatedProperty> properties{};  // in order of first appearance: the track order
    std::vector<Keyframe> keyframes{};           // in order of first appearance
    bool keyframesCapped = false, propertiesCapped = false;
};

// Where an @animation was defined: the same file and position defining it again is the same
// file inlined twice (two imports of it), not a second definition.
struct AnimationDefinition {
    std::shared_ptr<const Animation> animation;
    std::string file;
    int line = 0, column = 0;
};

// ---- Shared parse state (one per parseTheme call, across every inlined file).

enum class Base { None, Dark, Light, EditorDark, EditorLight };

struct State {
    const ThemeParseOptions& options;
    ThemeParseResult result;
    ThemeTokens tokens = themes::darkTokens();
    std::map<std::string, Value, std::less<>> scope;
    Base base = Base::None;
    std::vector<std::pair<Selector, StylePatch>> rules;
    std::vector<std::string> importStack;
    std::map<std::string, std::optional<std::string>, std::less<>> fileCache;
    std::map<std::string, std::optional<ResolvedImage>, std::less<>> imageCache;
    // texture() names asked this parse; nullopt when the resolver threw.
    std::map<std::string, std::optional<std::pair<TextureName, bool>>, std::less<>> textureCache;
    // The @animation blocks parsed so far, by name (rules may name them), and in parse order.
    std::map<std::string, AnimationDefinition, std::less<>> animations;
    std::vector<std::shared_ptr<const Animation>> animationOrder;
    // The @prompts entries, in file order (a later one for the same control wins).
    struct PromptDef {
        bool isKey = false;
        InputFamily family = InputFamily::Gamepad;
        GamepadButton button = GamepadButton::A;
        Key key = Key::Unknown;
        NineSlice icon;
    };
    std::vector<PromptDef> prompts;
    int animationCount = 0;
    std::size_t animationKeys = 0;  // keys created so far, against kMaxAnimationKeys
    bool keysCapped = false;
    int imports = 0;
    bool hasError = false;
    bool stop = false;
    bool tokensError = false;  // an @tokens definition failed (see the unknown-token backstop)

    explicit State(const ThemeParseOptions& o) : options(o) { seedScope(); }

    // Known tokens are always defined: their value is the current ThemeTokens field.
    void seedScope() {
        for (const auto& k : kKnownColors) scope[std::string(k.name)] = colorValue(tokens.palette.*k.member);
        for (const auto& k : kKnownNumbers) scope[std::string(k.name)] = numberValue(tokens.*k.member);
        for (const auto& k : kKnownShadows)
            scope[std::string(k.name)] = Value{.kind = Kind::Shadow, .shadow = tokens.*k.member};
        scope["font-family"] = Value{.kind = Kind::String, .text = tokens.fontFamily};
        scope["light"] = Value{.kind = Kind::Ident, .text = tokens.isLight ? "true" : "false"};
    }

    void report(Severity sev, const std::string& file, int line, int column, std::string message) {
        if (stop) return;
        const bool error = sev == Severity::Error;
        // Past the cap only the first Error is still kept, so ok() stays truthful.
        if (result.diagnostics.size() < kMaxDiagnostics || (error && !hasError))
            result.diagnostics.push_back({sev, file, line, column, std::move(message)});
        hasError = hasError || error;
        if (hasError && result.diagnostics.size() >= kMaxDiagnostics) stop = true;
    }

    void addFile(const std::string& path) {
        if (!fileSet.insert(path).second) return;
        result.files.push_back(path);
    }
    std::set<std::string, std::less<>> fileSet;  // result.files, for a linear addFile

    // The Error for a joined path outside options.root; nullopt when it may be read.
    std::optional<std::string> outsideRoot(const std::string& full) const {
        if (!options.root || isPathWithin(*options.root, full, options.pathStyle)) return std::nullopt;
        return "'" + full + "' is outside the theme root '" + *options.root + "'";
    }
};

// ---- Parser for one file's tokens.

class FileParser {
public:
    FileParser(State& st, std::string path, std::string_view source, bool root)
        : st_(st), path_(std::move(path)), toks_(Lexer(source).run()), root_(root) {}

    void run() {
        bool first = true;
        while (!st_.stop) {
            const Token& t = peek();
            if (t.kind == Tok::End) break;
            if (t.kind == Tok::Semicolon) {  // an empty statement
                next();
                continue;
            }
            statement(first);
            first = false;
        }
    }

private:
    // -- Token access. The token vector always ends with End, which is never consumed.
    const Token& peek(std::size_t ahead = 0) const {
        std::size_t k = pos_ + ahead;
        return k < toks_.size() ? toks_[k] : toks_.back();
    }
    const Token& next() {
        const Token& t = toks_[pos_];
        if (t.kind != Tok::End) ++pos_;
        return t;
    }
    bool at(Tok k) const { return peek().kind == k; }

    void diag(Severity sev, const Token& t, std::string message) {
        st_.report(sev, path_, t.line, t.column, t.kind == Tok::Invalid ? t.text : std::move(message));
    }
    void error(const Token& t, std::string message) { diag(Severity::Error, t, std::move(message)); }

    bool expect(Tok k, const char* what) {
        if (at(k)) {
            next();
            return true;
        }
        error(peek(), std::string("expected ") + what);
        return false;
    }
    // The end of a declaration or token definition: ';' (consumed) or '}' (left in place).
    bool endOfDeclaration() {
        if (at(Tok::Semicolon)) {
            next();
            return true;
        }
        if (at(Tok::RBrace)) return true;
        error(peek(), "expected ';'");
        return false;
    }
    bool endOfStatement() { return expect(Tok::Semicolon, "';'"); }

    // -- Error recovery.
    // Skips one top-level statement: through the next ';' outside braces, or through the '}'
    // that closes the first block (or a stray '}').
    void skipStatement() {
        int depth = 0;
        while (!at(Tok::End)) {
            const Token& t = next();
            if (t.kind == Tok::Semicolon && depth == 0) return;
            if (t.kind == Tok::LBrace) ++depth;
            if (t.kind == Tok::RBrace) {
                if (depth <= 1) return;
                --depth;
            }
        }
    }
    // Inside a block: skips through its closing '}'.
    void skipBlock() {
        int depth = 1;
        while (!at(Tok::End)) {
            const Token& t = next();
            if (t.kind == Tok::LBrace) ++depth;
            if (t.kind == Tok::RBrace && --depth == 0) return;
        }
    }
    // Skips a declaration's value: through its ';', or up to (not through) the '}' that closes
    // the block. Braces and parentheses inside the value are skipped whole.
    void skipDeclaration() {
        int depth = 0;
        while (!at(Tok::End)) {
            const Tok k = peek().kind;
            if (depth == 0 && k == Tok::RBrace) return;
            next();
            if (k == Tok::LBrace || k == Tok::LParen) ++depth;
            else if ((k == Tok::RBrace || k == Tok::RParen) && depth > 0) --depth;
            else if (k == Tok::Semicolon && depth == 0) return;
        }
    }

    // -- Statements.
    void statement(bool first) {
        const Token& t = peek();
        if (t.kind == Tok::At) {
            if (t.text == "base") {
                if (!root_) {
                    error(t, "@base is only allowed in the root theme file");
                    skipStatement();
                } else if (!first) {
                    error(t, "@base must be the first statement");
                    skipStatement();
                } else if (!baseStatement()) {
                    skipStatement();
                }
            } else if (t.text == "tokens") {
                tokensBlock();
            } else if (t.text == "import") {
                if (!importStatement()) skipStatement();
            } else if (t.text == "font") {
                if (!fontStatement()) skipStatement();
            } else if (t.text == "animation") {
                animationStatement();
            } else if (t.text == "prompts") {
                promptsStatement();
            } else {
                error(t, "unknown at-rule '@" + clip(t.text) + "'");
                skipStatement();
            }
            return;
        }
        if (t.kind == Tok::Ident || t.kind == Tok::Star || t.kind == Tok::Dot) {
            ruleStatement();
            return;
        }
        error(t, "expected a selector or an at-rule");
        skipStatement();
    }

    bool baseStatement() {
        next();
        const Token& v = peek();
        if (v.kind != Tok::Ident ||
            (v.text != "dark" && v.text != "light" && v.text != "editor-dark" &&
             v.text != "editor-light" && v.text != "none")) {
            error(v, "expected dark, light, editor-dark, editor-light or none after @base");
            return false;
        }
        next();
        if (!endOfStatement()) return false;
        if (v.text == "light") {
            st_.base = Base::Light;
            st_.tokens = themes::lightTokens();
            st_.seedScope();
        } else if (v.text == "editor-dark") {
            st_.base = Base::EditorDark;
            st_.tokens = themes::editorDarkTokens();
            st_.seedScope();
        } else if (v.text == "editor-light") {
            st_.base = Base::EditorLight;
            st_.tokens = themes::editorLightTokens();
            st_.seedScope();
        } else {
            st_.base = v.text == "dark" ? Base::Dark : Base::None;
        }
        return true;
    }

    bool fontStatement() {
        next();
        auto family = expectValue(Kind::String, 0);
        if (!family) return false;
        const Token* fileTok = &peek();
        auto file = expectValue(Kind::String, 0);
        if (!file || !endOfStatement()) return false;
        ThemeFontRef ref{family->text, joinThemePath(path_, file->text), path_, fileTok->line, fileTok->column};
        if (auto outside = st_.outsideRoot(ref.path)) {
            error(*fileTok, std::move(*outside));
            return true;
        }
        for (const auto& f : st_.result.fonts)
            if (f.family == ref.family && f.path == ref.path) return true;
        st_.result.fonts.push_back(std::move(ref));
        return true;
    }

    bool importStatement() {
        next();
        const Token& p = peek();
        if (p.kind != Tok::String) {
            error(p, "expected a quoted path after @import");
            return false;
        }
        next();
        if (!endOfStatement()) return false;
        importFile(p);
        return true;
    }

    void importFile(const Token& p) {
        const std::string full = joinThemePath(path_, p.text);
        for (const auto& open : st_.importStack) {
            if (open == full) {
                std::string chain;
                for (const auto& f : st_.importStack) chain += f + " -> ";
                error(p, "import cycle: " + chain + full);
                return;
            }
        }
        if (st_.importStack.size() > kMaxImportDepth) {
            error(p, "imports nest deeper than 16 files");
            return;
        }
        if (++st_.imports > kMaxImports) {
            if (st_.imports == kMaxImports + 1) error(p, "too many imports (more than 256 files inlined)");
            return;
        }
        if (auto outside = st_.outsideRoot(full)) {
            error(p, std::move(*outside));
            return;
        }
        if (!st_.options.read) {
            error(p, "cannot import '" + full + "': no file reader");
            return;
        }
        auto cached = st_.fileCache.find(full);
        if (cached == st_.fileCache.end()) {
            st_.addFile(full);
            cached = st_.fileCache.emplace(full, st_.options.read(full)).first;
        }
        if (!cached->second) {
            error(p, "cannot read '" + full + "'");
            return;
        }
        st_.importStack.push_back(full);
        FileParser(st_, full, *cached->second, false).run();
        st_.importStack.pop_back();
    }

    void tokensBlock() {
        next();
        if (!expect(Tok::LBrace, "'{' after @tokens")) {
            skipStatement();
            return;
        }
        while (!st_.stop) {
            if (at(Tok::RBrace)) {
                next();
                return;
            }
            if (at(Tok::Semicolon)) {
                next();
                continue;
            }
            if (at(Tok::End)) {
                error(peek(), "expected '}'");
                return;
            }
            const std::size_t start = pos_;
            if (!tokenDefinition()) {
                // Recover per definition, so one typo does not leave every later token
                // undefined: skip the rest of this one (unless it already ended at its ';').
                st_.tokensError = true;
                if (pos_ == start || toks_[pos_ - 1].kind != Tok::Semicolon) skipDeclaration();
            }
        }
    }

    bool tokenDefinition() {
        const Token& name = peek();
        if (name.kind != Tok::Ident || isReservedColorName(name.text)) {
            error(name, "expected a token name");
            return false;
        }
        next();
        if (!expect(Tok::Colon, "':' after the token name")) return false;
        const Token& first = peek();
        auto v = tokenValue();
        if (!v || !endOfDeclaration()) return false;
        return defineToken(name.text, std::move(*v), first);
    }

    // One value, or a shadow (x y blur colour).
    std::optional<Value> tokenValue() {
        const Token& first = peek();
        auto v = anyValue(0);
        if (!v) return std::nullopt;
        if (v->kind == Kind::RelativeMix) {
            error(first, "a relative mix(colour, percentage) cannot be a token; give mix() three arguments");
            return std::nullopt;
        }
        if (at(Tok::Semicolon) || at(Tok::RBrace)) return v;
        if (v->kind != Kind::Number) {
            error(peek(), "expected ';'");
            return std::nullopt;
        }
        auto shadow = shadowAfterX(v->number);
        if (!shadow) return std::nullopt;
        return Value{.kind = Kind::Shadow, .shadow = *shadow};
    }

    bool defineToken(const std::string& name, Value v, const Token& where) {
        auto mismatch = [&](Kind want) {
            error(where, "token '" + clip(name) + "' must be " + kindName(want));
            return false;
        };
        ThemeTokens& k = st_.tokens;
        bool known = false;
        for (const auto& c : kKnownColors) {
            if (c.name != name) continue;
            if (v.kind != Kind::Color) return mismatch(Kind::Color);
            k.palette.*c.member = v.color;
            known = true;
        }
        for (const auto& n : kKnownNumbers) {
            if (n.name != name) continue;
            if (v.kind != Kind::Number) return mismatch(Kind::Number);
            k.*n.member = v.number;
            known = true;
        }
        for (const auto& s : kKnownShadows) {
            if (s.name != name) continue;
            if (v.kind != Kind::Shadow) return mismatch(Kind::Shadow);
            k.*s.member = v.shadow;
            known = true;
        }
        if (!known && name == "font-family") {
            if (v.kind != Kind::String) return mismatch(Kind::String);
            k.fontFamily = v.text;
        }
        if (!known && name == "light") {
            if (v.kind != Kind::Ident || (v.text != "true" && v.text != "false")) {
                error(where, "token 'light' must be true or false");
                return false;
            }
            k.isLight = v.text == "true";
        }
        st_.scope[name] = std::move(v);
        return true;
    }

    // -- Rules.
    void ruleStatement() {
        std::vector<Selector> selectors;
        if (!selectorList(selectors)) {
            skipStatement();
            return;
        }
        next();  // '{'
        StylePatch patch;
        effectSlots_ = 0;
        while (!st_.stop) {
            const Token& t = peek();
            if (t.kind == Tok::RBrace) {
                next();
                for (auto& sel : selectors) st_.rules.emplace_back(std::move(sel), patch);
                return;
            }
            if (t.kind == Tok::Semicolon) {
                next();
                continue;
            }
            if (t.kind == Tok::End) {
                error(t, "expected '}'");
                return;
            }
            if (!declaration(patch)) {
                skipBlock();
                return;
            }
        }
    }

    bool selectorList(std::vector<Selector>& out) {
        while (true) {
            Selector sel;
            if (!compoundSelector(sel)) return false;
            out.push_back(std::move(sel));
            if (at(Tok::LBrace)) return true;
            if (!at(Tok::Comma)) {
                const Token& t = peek();
                if (t.spaceBefore && (t.kind == Tok::Ident || t.kind == Tok::Star || t.kind == Tok::Dot ||
                                      t.kind == Tok::Colon || t.kind == Tok::DoubleColon))
                    error(t, "descendant selectors are not supported (no spaces inside a selector)");
                else
                    error(t, "expected '{' or ','");
                return false;
            }
            next();
        }
    }

    // A name that must follow the previous token directly (".tag", "::part", ":state").
    std::optional<std::string> attachedName(const char* what) {
        const Token& t = peek();
        if (t.kind != Tok::Ident || t.spaceBefore) {
            error(t, std::string("expected ") + what);
            return std::nullopt;
        }
        next();
        return t.text;
    }

    bool compoundSelector(Selector& sel) {
        const Token& start = peek();
        bool any = false;
        if (start.kind == Tok::Ident) {
            sel.type = start.text;
            next();
            any = true;
        } else if (start.kind == Tok::Star) {
            next();
            any = true;
        }
        if (at(Tok::Dot) && !(any && peek().spaceBefore)) {
            next();
            auto tag = attachedName("a tag name after '.'");
            if (!tag) return false;
            sel.tag = *tag;
            any = true;
        }
        if (!any) {
            error(start, "expected a selector");
            return false;
        }
        if (at(Tok::Dot) && !peek().spaceBefore) {
            error(peek(), "a selector has at most one tag");
            return false;
        }
        if (at(Tok::DoubleColon) && !peek().spaceBefore) {
            next();
            auto part = attachedName("a part name after '::'");
            if (!part) return false;
            sel.part = *part;
        }
        while (at(Tok::Colon) && !peek().spaceBefore) {
            next();
            const Token& name = peek();
            auto state = attachedName("a state name after ':'");
            if (!state) return false;
            auto bit = stateBit(*state);
            if (!bit) {
                // The known states are listed after a name short enough to be a typo; a clipped
                // name keeps the message short.
                std::string msg = "unknown state ':" + clip(*state) + "'";
                if (state->size() <= kMaxQuoted) msg += " (hover, pressed, focus, disabled, checked, readonly, invalid)";
                error(name, msg);
                return false;
            }
            sel.states |= *bit;
        }
        if (at(Tok::DoubleColon) && !peek().spaceBefore) {
            error(peek(), "the ::part comes before the :states");
            return false;
        }
        return true;
    }

    // name ':' value (';' | before '}'). An unknown property warns and is skipped.
    bool declaration(StylePatch& patch) {
        const Token& name = peek();
        if (name.kind != Tok::Ident) {
            error(name, "expected a property name");
            return false;
        }
        next();
        if (!expect(Tok::Colon, "':' after the property name")) return false;
        const std::string& n = name.text;
        if (n == "background" || n == "color" || n == "border-color") {
            auto v = colorOrMix();
            if (!v) return false;
            auto& abs = n == "background" ? patch.background : n == "color" ? patch.foreground : patch.border;
            auto& rel = n == "background" ? patch.backgroundMix
                        : n == "color"    ? patch.foregroundMix
                                          : patch.borderMix;
            if (v->kind == Kind::Color) {
                abs = v->color;
                rel.reset();
            } else {
                rel = v->mix;
                abs.reset();
            }
        } else if (n == "border-width" || n == "radius" || n == "font-size" || n == "transition") {
            auto v = expectValue(Kind::Number, 0);
            if (!v) return false;
            auto& field = n == "border-width" ? patch.borderWidth
                          : n == "radius"     ? patch.radius
                          : n == "font-size"  ? patch.fontSize
                                              : patch.transitionSeconds;
            field = v->number;
        } else if (n == "padding") {
            auto p = padding();
            if (!p) return false;
            patch.padding = *p;
        } else if (n == "shadow") {
            const Token& first = peek();
            auto v = expectValue(std::nullopt, 0, "a shadow (x y blur colour) or none");
            if (!v) return false;
            if (v->kind == Kind::Ident && v->text == "none") {
                patch.shadow.reset();
                patch.clearShadow = true;
            } else if (v->kind == Kind::Shadow || v->kind == Kind::Number) {
                std::optional<Shadow> s = v->kind == Kind::Shadow ? v->shadow : shadowAfterX(v->number);
                if (!s) return false;
                patch.shadow = *s;
                patch.clearShadow = false;
            } else {
                error(first, "expected a shadow (x y blur colour) or none");
                return false;
            }
        } else if (n == "focus-ring") {
            const Token& first = peek();
            auto v = expectValue(std::nullopt, 0, "a focus ring (width offset colour) or none");
            if (!v) return false;
            if (v->kind == Kind::Ident && v->text == "none") {
                patch.focusRing = FocusRing{};
            } else if (v->kind == Kind::Number) {
                auto offset = expectValue(Kind::Number, 0);
                if (!offset) return false;
                auto color = expectValue(Kind::Color, 0);
                if (!color) return false;
                patch.focusRing = FocusRing{color->color, v->number, offset->number};
            } else {
                error(first, "expected a focus ring (width offset colour) or none");
                return false;
            }
        } else if (n == "skin" || n == "mark" || n == "focus-ring-skin") {
            auto& field = n == "skin" ? patch.skin : n == "mark" ? patch.mark : patch.focusRingSkin;
            bool& clear = n == "skin" ? patch.clearSkin : n == "mark" ? patch.clearMark : patch.clearFocusRingSkin;
            if (!imageProperty(field, clear)) return false;
        } else if (n == "skin-tint" || n == "mark-tint") {
            const Token& first = peek();
            auto v = expectValue(std::nullopt, 0, "a colour or none");
            if (!v) return false;
            auto& field = n == "skin-tint" ? patch.skinTint : patch.markTint;
            if (v->kind == Kind::Color) {
                field = v->color;
            } else if (v->kind == Kind::Ident && v->text == "none") {
                field = Color{255, 255, 255, 255};  // no tint
            } else {
                error(first, "expected a colour or none");
                return false;
            }
        } else if (n == "skin-fit") {
            auto v = keyword({"stretch", "reveal", "none"}, "expected stretch, reveal or none");
            if (!v) return false;
            patch.skinFit = *v == "reveal" ? SkinFit::Reveal : SkinFit::Stretch;
        } else if (n == "overscroll") {
            auto v = keyword({"platform", "none", "bounce", "stretch"}, "expected platform, none, bounce or stretch");
            if (!v) return false;
            patch.overscroll = *v == "bounce"    ? Overscroll::Bounce
                               : *v == "stretch" ? Overscroll::Stretch
                               : *v == "none"    ? Overscroll::Off
                                                 : Overscroll::Platform;
        } else if (n == "image-rendering") {
            auto v = keyword({"smooth", "pixelated", "none"}, "expected smooth, pixelated or none");
            if (!v) return false;
            patch.imageFilter = *v == "pixelated" ? TextureFilter::Nearest : TextureFilter::Linear;
        } else if (n == "font-family") {
            auto v = expectValue(Kind::String, 0);
            if (!v) return false;
            patch.fontFamily = v->text;
        } else if (n == "font-weight") {
            const Token& first = peek();
            auto v = expectValue(std::nullopt, 0, "a font weight (100 to 900, normal or bold)");
            if (!v) return false;
            if (v->kind == Kind::Number && !std::isnan(v->number)) {
                patch.fontWeight = static_cast<int>(std::lround(std::clamp(v->number, 100.f, 900.f)));
            } else if (v->kind == Kind::Ident && (v->text == "normal" || v->text == "bold")) {
                patch.fontWeight = v->text == "bold" ? 700 : 400;
            } else {
                error(first, "expected a font weight (100 to 900, normal or bold)");
                return false;
            }
        } else if (n == "font-style") {
            auto v = keyword({"normal", "italic"}, "expected normal or italic");
            if (!v) return false;
            patch.fontItalic = *v == "italic";
        } else if (n == "line-height" || n == "letter-spacing") {
            const Token& first = peek();
            auto v = expectValue(std::nullopt, 0, "a number or normal");
            if (!v) return false;
            float value = 0;
            if (v->kind == Kind::Number && !std::isnan(v->number)) {
                // A line height multiplies the font's: below 0 it is the font's own (0).
                value = n == "line-height" ? std::max(v->number, 0.f) : v->number;
            } else if (!(v->kind == Kind::Ident && v->text == "normal")) {
                error(first, "expected a number or normal");
                return false;
            }
            (n == "line-height" ? patch.lineHeight : patch.letterSpacing) = value;
        } else if (n == "text-outline") {
            const Token& first = peek();
            auto v = expectValue(std::nullopt, 0, "a text outline (width colour) or none");
            if (!v) return false;
            if (v->kind == Kind::Ident && v->text == "none") {
                patch.textOutline.reset();
                patch.clearTextOutline = true;
            } else if (v->kind == Kind::Number) {
                auto color = expectValue(Kind::Color, 0);
                if (!color) return false;
                patch.textOutline = TextOutline{std::isnan(v->number) ? 0.f : std::max(v->number, 0.f), color->color};
                patch.clearTextOutline = false;
            } else {
                error(first, "expected a text outline (width colour) or none");
                return false;
            }
        } else if (n == "text-shadow") {
            auto ts = textShadow();
            if (!ts) return false;
            patch.textShadow = *ts;
            patch.clearTextShadow = !*ts;
        } else if (n == "transition-ease") {
            auto e = easing();
            if (!e) return false;
            patch.transitionEase = *e;
        } else if (n == "on-appear" || n == "on-disappear" || n == "on-enter" || n == "on-leave") {
            auto a = animationReference();
            if (!a) return false;
            auto& field = n == "on-appear"      ? patch.onAppear
                          : n == "on-disappear" ? patch.onDisappear
                          : n == "on-enter"     ? patch.onEnter
                                                : patch.onLeave;
            field = std::move(*a);
        } else if (isEffectProperty(n)) {
            if (!effectDeclaration(name, patch)) return false;
        } else {
            diag(Severity::Warning, name, "unknown property '" + clip(n) + "'");
            skipDeclaration();
            return true;
        }
        return endOfDeclaration();
    }

    // -- Effects (effects.hpp). Each property fills one slot of Style::effects; none removes it.

    enum : std::uint8_t { kSpreadSlot = 1, kColorSlot = 2, kDeformSlot = 4, kBackdropSlot = 8, kShaderSlot = 16 };

    static bool isEffectProperty(std::string_view n) {
        for (std::string_view k : {"glow", "outline", "shadow-shape", "tint", "desaturate", "dissolve", "shine",
                                   "wobble", "ripple", "pulse", "backdrop-blur", "shader", "isolate", "effects"})
            if (n == k) return true;
        return false;
    }

    static std::uint8_t effectSlot(std::string_view n) {
        if (n == "glow" || n == "outline" || n == "shadow-shape") return kSpreadSlot;
        if (n == "tint" || n == "desaturate" || n == "dissolve" || n == "shine") return kColorSlot;
        if (n == "wobble" || n == "ripple" || n == "pulse") return kDeformSlot;
        if (n == "backdrop-blur") return kBackdropSlot;
        return kShaderSlot;
    }

    // Only one property per slot applies in a rule: a later one wins, with a Warning.
    void markEffectSlot(const Token& name, std::uint8_t slot) {
        if (effectSlots_ & slot) {
            const char* slotName = slot == kSpreadSlot  ? "spread"
                                   : slot == kColorSlot ? "color"
                                   : slot == kDeformSlot ? "deform"
                                   : slot == kBackdropSlot ? "backdrop"
                                                           : "shader";
            diag(Severity::Warning, name, std::string("effect slot ") + slotName + " set twice");
        }
        effectSlots_ = static_cast<std::uint8_t>(effectSlots_ | slot);
    }

    // `none` as the whole value.
    bool atNone() const {
        const Tok after = peek(1).kind;
        return peek().kind == Tok::Ident && peek().text == "none" &&
               (after == Tok::Semicolon || after == Tok::RBrace || after == Tok::End);
    }

    std::optional<float> effectNumber() {
        auto v = expectValue(Kind::Number, 0);
        if (!v) return std::nullopt;
        return v->number;
    }
    // A number, or a percentage as a fraction (an amount).
    std::optional<float> effectAmount() {
        const Token& t = peek();
        auto v = expectValue(std::nullopt, 0, "a number or a percentage");
        if (!v) return std::nullopt;
        if (v->kind == Kind::Number || v->kind == Kind::Percent) return v->number;
        error(t, "expected a number or a percentage");
        return std::nullopt;
    }
    std::optional<Color> effectColor() {
        auto v = expectValue(Kind::Color, 0);
        if (!v) return std::nullopt;
        return v->color;
    }
    // A whole number from lo to hi.
    std::optional<double> wholeNumber(double lo, double hi) {
        const Token& t = peek();
        auto v = expectValue(Kind::Number, 0);
        if (!v) return std::nullopt;
        const double d = v->number;
        if (!(d >= lo && d <= hi) || d != static_cast<double>(static_cast<std::int64_t>(d))) {
            error(t, "expected a whole number from " + std::to_string(static_cast<std::int64_t>(lo)) + " to " +
                         std::to_string(static_cast<std::int64_t>(hi)));
            return std::nullopt;
        }
        return d;
    }

    // One effect property's value (the caller ends the declaration).
    bool effectDeclaration(const Token& name, StylePatch& patch) {
        const std::string& n = name.text;
        if (n == "effects") {
            if (!atNone()) {
                error(peek(), "expected none");
                return false;
            }
            next();
            // Clears the effects the lower-specificity rules set, and what this rule set so far.
            patch.spread.reset();
            patch.colorEffect.reset();
            patch.deform.reset();
            patch.backdrop.reset();
            patch.shader.reset();
            patch.isolate.reset();
            patch.clearSpread = patch.clearColorEffect = patch.clearDeform = patch.clearBackdrop =
                patch.clearShader = false;
            patch.clearEffects = true;
            effectSlots_ = 0;
            return true;
        }
        if (n == "isolate") {
            const Token& t = peek();
            auto v = expectValue(std::nullopt, 0, "true, false or none");
            if (!v) return false;
            if (v->kind != Kind::Ident || (v->text != "true" && v->text != "false" && v->text != "none")) {
                error(t, "expected true, false or none");
                return false;
            }
            patch.isolate = v->text == "true";
            return true;
        }
        const std::uint8_t slot = effectSlot(n);
        if (atNone()) {
            next();
            markEffectSlot(name, slot);
            switch (slot) {
                case kSpreadSlot: patch.spread.reset(); patch.clearSpread = true; break;
                case kColorSlot: patch.colorEffect.reset(); patch.clearColorEffect = true; break;
                case kDeformSlot: patch.deform.reset(); patch.clearDeform = true; break;
                case kBackdropSlot: patch.backdrop.reset(); patch.clearBackdrop = true; break;
                default: patch.shader.reset(); patch.clearShader = true; break;
            }
            return true;
        }
        if (slot == kSpreadSlot) {
            SpreadEffect fx{.kind = n == "glow"      ? SpreadKind::Glow
                                    : n == "outline" ? SpreadKind::Outline
                                                     : SpreadKind::DropShadow};
            auto c = effectColor();
            if (!c) return false;
            fx.color = *c;
            auto r = effectNumber();
            if (!r) return false;
            fx.radius = *r;
            if (fx.kind == SpreadKind::Glow && !atDeclarationEnd()) {
                auto strength = effectNumber();
                if (!strength) return false;
                fx.strength = *strength;
            } else if (fx.kind == SpreadKind::DropShadow) {
                auto dx = effectNumber();
                if (!dx) return false;
                auto dy = effectNumber();
                if (!dy) return false;
                fx.offset = {*dx, *dy};
            }
            markEffectSlot(name, slot);
            patch.spread = fx;
            patch.clearSpread = false;
            return true;
        }
        if (slot == kColorSlot) {
            ColorEffect fx{.kind = n == "tint"         ? ColorEffectKind::Tint
                                   : n == "desaturate" ? ColorEffectKind::Desaturate
                                   : n == "dissolve"   ? ColorEffectKind::Dissolve
                                                       : ColorEffectKind::Shine};
            if (fx.kind == ColorEffectKind::Tint || fx.kind == ColorEffectKind::Shine) {
                auto c = effectColor();
                if (!c) return false;
                fx.color = *c;
            }
            if (fx.kind == ColorEffectKind::Shine) {
                auto angle = effectNumber();
                if (!angle) return false;
                auto width = effectNumber();
                if (!width) return false;
                auto speed = effectNumber();
                if (!speed) return false;
                fx.angle = *angle;
                fx.width = *width;
                fx.speed = *speed;
            } else {
                auto amount = effectAmount();
                if (!amount) return false;
                fx.amount = *amount;
            }
            if (fx.kind == ColorEffectKind::Dissolve) {
                auto c = effectColor();
                if (!c) return false;
                fx.color = *c;
                if (!atDeclarationEnd()) {
                    auto seed = wholeNumber(0, 4294967295.0);
                    if (!seed) return false;
                    fx.seed = static_cast<std::uint32_t>(*seed);
                }
            }
            markEffectSlot(name, slot);
            patch.colorEffect = fx;
            patch.clearColorEffect = false;
            return true;
        }
        if (slot == kDeformSlot) {
            DeformEffect fx{.kind = n == "wobble"   ? DeformKind::Wobble
                                    : n == "ripple" ? DeformKind::Ripple
                                                    : DeformKind::ScalePulse};
            if (fx.kind == DeformKind::ScalePulse) {
                // The amplitude in percent: 5 or 5%.
                const Token& t = peek();
                auto v = expectValue(std::nullopt, 0, "a percentage");
                if (!v) return false;
                if (v->kind != Kind::Number && v->kind != Kind::Percent) {
                    error(t, "expected a percentage");
                    return false;
                }
                fx.amplitude = v->kind == Kind::Percent ? v->number * 100 : v->number;
            } else {
                auto amplitude = effectNumber();
                if (!amplitude) return false;
                auto frequency = effectNumber();
                if (!frequency) return false;
                fx.amplitude = *amplitude;
                fx.frequency = *frequency;
            }
            auto speed = effectNumber();
            if (!speed) return false;
            fx.speed = *speed;
            if (fx.kind == DeformKind::Wobble && !atDeclarationEnd()) {
                auto gx = wholeNumber(1, 64);
                if (!gx) return false;
                auto gy = wholeNumber(1, 64);
                if (!gy) return false;
                fx.gridX = static_cast<int>(*gx);
                fx.gridY = static_cast<int>(*gy);
            }
            markEffectSlot(name, slot);
            patch.deform = fx;
            patch.clearDeform = false;
            return true;
        }
        if (slot == kBackdropSlot) {
            BackdropBlur fx{};
            auto r = effectNumber();
            if (!r) return false;
            fx.radius = *r;
            if (!atDeclarationEnd()) {
                auto c = effectColor();
                if (!c) return false;
                fx.tint = *c;
            }
            markEffectSlot(name, slot);
            patch.backdrop = fx;
            patch.clearBackdrop = false;
            return true;
        }
        // shader: <name> [<p0> ... <p15>]
        const Token& nameTok = peek();
        if (nameTok.kind != Tok::Ident && nameTok.kind != Tok::String) {
            error(nameTok, "expected a shader name or none");
            return false;
        }
        next();
        CustomShader fx{};
        std::size_t count = 0;
        while (!atDeclarationEnd()) {
            const Token& t = peek();
            auto p = effectNumber();
            if (!p) return false;
            if (count == fx.params.size()) {
                error(t, "a shader takes at most 16 parameters");
                return false;
            }
            fx.params[count++] = *p;
        }
        fx.id = st_.options.resolveShader ? st_.options.resolveShader(nameTok.text) : ShaderId::Invalid;
        if (fx.id == ShaderId::Invalid) {
            diag(Severity::Warning, nameTok, "unknown shader '" + clip(nameTok.text) + "'");
            return true;  // ignored
        }
        markEffectSlot(name, slot);
        patch.shader = fx;
        patch.clearShader = false;
        return true;
    }

    std::optional<Insets> padding() {
        float v[5] = {};
        int count = 0;
        const Token& first = peek();
        do {
            auto n = expectValue(Kind::Number, 0);
            if (!n) return std::nullopt;
            if (count == 4) {
                error(first, "padding takes 1, 2 or 4 numbers");
                return std::nullopt;
            }
            v[count++] = n->number;
        } while (!at(Tok::Semicolon) && !at(Tok::RBrace) && !at(Tok::End));
        // CSS order: top right bottom left. Insets is {left, top, right, bottom}.
        switch (count) {
            case 1: return Insets::all(v[0]);
            case 2: return Insets{v[1], v[0], v[1], v[0]};
            case 4: return Insets{v[3], v[0], v[1], v[2]};
            default:
                error(first, "padding takes 1, 2 or 4 numbers");
                return std::nullopt;
        }
    }

    // text-shadow: none (an empty inner optional), x y [blur] colour, or a shadow token.
    std::optional<std::optional<TextShadow>> textShadow() {
        const Token& first = peek();
        constexpr const char* kWhat = "a text shadow (x y [blur] colour) or none";
        auto v = expectValue(std::nullopt, 0, kWhat);
        if (!v) return std::nullopt;
        const auto blurOf = [](float b) { return std::isnan(b) ? 0.f : std::max(b, 0.f); };
        if (v->kind == Kind::Ident && v->text == "none") return std::optional<TextShadow>{};
        if (v->kind == Kind::Shadow)
            return std::optional<TextShadow>{TextShadow{v->shadow.offset, blurOf(v->shadow.blur), v->shadow.color}};
        if (v->kind != Kind::Number) {
            error(first, std::string("expected ") + kWhat);
            return std::nullopt;
        }
        auto y = expectValue(Kind::Number, 0);
        if (!y) return std::nullopt;
        const Token& third = peek();
        auto w = expectValue(std::nullopt, 0, "a blur or a colour");
        if (!w) return std::nullopt;
        float blur = 0;
        if (w->kind == Kind::Number) {
            blur = blurOf(w->number);
            w = expectValue(Kind::Color, 0);
            if (!w) return std::nullopt;
        } else if (w->kind != Kind::Color) {
            error(third, "expected a blur or a colour");
            return std::nullopt;
        }
        return std::optional<TextShadow>{TextShadow{{v->number, y->number}, blur, w->color}};
    }

    std::optional<Shadow> shadowAfterX(float x) {
        auto y = expectValue(Kind::Number, 0);
        if (!y) return std::nullopt;
        auto blur = expectValue(Kind::Number, 0);
        if (!blur) return std::nullopt;
        auto color = expectValue(Kind::Color, 0);
        if (!color) return std::nullopt;
        return Shadow{{x, y->number}, blur->number, color->color};
    }

    bool isCall(std::string_view name) const {
        return peek().kind == Tok::Ident && peek().text == name && peek(1).kind == Tok::LParen &&
               !peek(1).spaceBefore;
    }

    // -- Skin images (skin, mark, focus-ring-skin).
    //
    // <image>  = image("path"[, x, y, w, h][, <d>x])
    //          | texture("name"[, x, y, w, h][, <d>x])
    //          | image-set(<image() or texture()>[, ...])
    //          | frames(<image>, <count>, <fps>[, <columns>[, <gap>]][, loop | once])
    // value    = none | <image> | nine-slice(<image>, <slices>)
    // Slices are layout units, multiplied by the image's density into texture pixels. For
    // image() (and image-set() entries) the region and the frames gap are in the same 1x units
    // and multiplied likewise; for texture() they are in the resolved texture's pixels.

    static bool isImageFunction(std::string_view n) {
        return n == "nine-slice" || n == "image" || n == "image-set" || n == "texture" || n == "frames";
    }

    // One of `words` as the whole value; reports `message` otherwise.
    std::optional<std::string> keyword(std::initializer_list<std::string_view> words, const char* message) {
        const Token& t = peek();
        if (t.kind == Tok::Ident && (peek(1).kind != Tok::LParen || peek(1).spaceBefore)) {
            for (std::string_view w : words) {
                if (t.text == w) {
                    next();
                    return t.text;
                }
            }
        }
        error(t, message);
        return std::nullopt;
    }

    bool imageProperty(std::optional<NineSlice>& field, bool& clear) {
        if (atNone()) {
            next();
            field.reset();
            clear = true;
            return true;
        }
        std::optional<NineSlice> image;
        if (isCall("nine-slice")) {
            next();
            next();
            image = imageValue(true);
            if (!image) return false;
            if (!expect(Tok::Comma, "',' and the slice sizes")) return false;
            float s[5] = {};
            int count = 0;
            const Token& firstSlice = peek();
            do {
                auto n = expectValue(Kind::Number, 0);
                if (!n) return false;
                if (count == 4) break;
                s[count++] = n->number;
            } while (!at(Tok::RParen) && !at(Tok::End));
            if (count == 3 || !at(Tok::RParen)) {
                error(firstSlice, "nine-slice takes 1, 2 or 4 slice numbers");
                return false;
            }
            next();
            // Layout units to texture pixels.
            const float d = image->density;
            image->slice = count == 1   ? Insets::all(s[0] * d)
                           : count == 2 ? Insets{s[1] * d, s[0] * d, s[1] * d, s[0] * d}
                                        : Insets{s[3] * d, s[0] * d, s[1] * d, s[2] * d};
        } else if (atImageCall(true)) {
            image = imageValue(true);
            if (!image) return false;
        } else {
            error(peek(), "expected an image (image(), texture(), image-set() or frames()), nine-slice(...) or none");
            return false;
        }
        field = std::move(*image);
        clear = false;
        return true;
    }

    bool atImageCall(bool framesOk) const {
        return isCall("image") || isCall("texture") || isCall("image-set") || (framesOk && isCall("frames"));
    }

    // image("path" ...) or texture("name" ...), not yet resolved.
    struct ImageSpec {
        bool texture = false;
        Token where{};
        std::string path{};
        Rect region{};
        float density = 1;
    };

    std::optional<float> densityValue() {
        const Token& t = peek();
        if (t.kind != Tok::Density) {
            error(t, "expected a density such as 2x");
            return std::nullopt;
        }
        if (!(t.number > 0)) {
            error(t, "a density must be greater than 0");
            return std::nullopt;
        }
        next();
        return t.number;
    }

    std::optional<ImageSpec> imageSpec() {
        ImageSpec spec;
        const Token& fn = next();
        spec.texture = fn.text == "texture";
        next();  // '('
        const char* shape = spec.texture
                                ? "',' (texture() takes a name, then optionally x, y, w, h and a density such as 2x)"
                                : "',' (image() takes a path, then optionally x, y, w, h and a density such as 2x)";
        spec.where = peek();
        auto path = expectValue(Kind::String, 0, spec.texture ? "a texture name string" : "a path string");
        if (!path) return std::nullopt;
        spec.path = path->text;
        if (at(Tok::Comma) && peek(1).kind != Tok::Density) {
            // Whole numbers, clamped to 0 to 16384.
            float r[4] = {};
            for (float& v : r) {
                if (!expect(Tok::Comma, shape)) return std::nullopt;
                auto n = integerValue();
                if (!n) return std::nullopt;
                v = std::clamp(*n, 0.f, kMaxRegion);
            }
            spec.region = Rect{r[0], r[1], r[2], r[3]};
        }
        if (at(Tok::Comma)) {
            next();
            auto d = densityValue();
            if (!d) return std::nullopt;
            spec.density = *d;
        }
        if (!expect(Tok::RParen, spec.texture ? "')' after texture(...)" : "')' after image(...)")) return std::nullopt;
        return spec;
    }

    // Loads (image) or names (texture) a spec.
    std::optional<NineSlice> resolveSpec(const ImageSpec& spec) {
        NineSlice n;
        n.region = spec.region;
        if (spec.texture) {
            auto id = resolveTexture(spec.where, spec.path);
            if (!id) return std::nullopt;
            n.name = *id;
            n.density = std::min(spec.density, kMaxDensity);
            return n;
        }
        auto image = resolveImage(spec.where, spec.path);
        if (!image) return std::nullopt;
        n.texture = image->texture;
        n.textureSize = image->textureSize;
        // Capped as sanitize caps it, before it scales the region, slices and gap.
        n.density = std::min(spec.density * image->density, kMaxDensity);
        // An image's region is in 1x units, like its slices: times the total density into
        // texture pixels, so one theme picks the same art at every raster scale (sanitize
        // clamps it to the texture). A texture() region stays in the resolved texture's pixels.
        const float d = n.density;
        n.region = Rect{spec.region.x * d, spec.region.y * d, spec.region.w * d, spec.region.h * d};
        return n;
    }

    std::optional<NineSlice> imageValue(bool framesOk) {
        if (framesOk && isCall("frames")) return framesValue();
        if (isCall("image") || isCall("texture")) {
            auto spec = imageSpec();
            if (!spec) return std::nullopt;
            return resolveSpec(*spec);
        }
        if (isCall("image-set")) return imageSet();
        error(peek(), framesOk ? "expected image(), texture(), image-set() or frames()"
                               : "expected image(), texture() or image-set()");
        return std::nullopt;
    }

    // image-set(a, b, ...): the smallest density at or above imageScale, else the largest. Only
    // the chosen entry is loaded.
    std::optional<NineSlice> imageSet() {
        next();
        next();
        std::vector<ImageSpec> specs;
        do {
            if (!specs.empty()) next();  // ','
            if (!isCall("image") && !isCall("texture")) {
                error(peek(), "expected image() or texture() in image-set()");
                return std::nullopt;
            }
            auto spec = imageSpec();
            if (!spec) return std::nullopt;
            specs.push_back(std::move(*spec));
        } while (at(Tok::Comma));
        if (!expect(Tok::RParen, "',' or ')' in image-set()")) return std::nullopt;
        const float scale = st_.options.imageScale > 0 && std::isfinite(st_.options.imageScale)
                                ? st_.options.imageScale
                                : 1.f;
        const ImageSpec* above = nullptr;
        const ImageSpec* largest = &specs.front();
        for (const ImageSpec& spec : specs) {
            if (spec.density >= scale && (!above || spec.density < above->density)) above = &spec;
            if (spec.density > largest->density) largest = &spec;
        }
        st_.result.scaleDependent = true;
        return resolveSpec(above ? *above : *largest);
    }

    // A whole number (else "expected an integer"), bounded before any narrowing.
    std::optional<float> integerValue() {
        const Token& t = peek();
        auto v = expectValue(Kind::Number, 0);
        if (!v) return std::nullopt;
        if (v->number != std::floor(v->number)) {
            error(t, "expected an integer");
            return std::nullopt;
        }
        return v->number;
    }

    // frames(<image>, count, fps[, columns[, gap]][, loop | once]). Columns are clamped to 0 to
    // 1024 and the gap to 0 to 4096 (sanitize's bounds) before narrowing.
    std::optional<NineSlice> framesValue() {
        next();
        next();
        auto image = imageValue(false);
        if (!image) return std::nullopt;
        SkinFrames& f = image->frames;
        if (!expect(Tok::Comma, "',' and the frame count")) return std::nullopt;
        const Token& countTok = peek();
        auto count = integerValue();
        if (!count) return std::nullopt;
        if (!(*count >= 1 && *count <= kMaxFrameCount)) {
            error(countTok, "frame count must be 1 to 1024");
            return std::nullopt;
        }
        f.count = static_cast<std::uint16_t>(*count);
        if (!expect(Tok::Comma, "',' and the frames per second")) return std::nullopt;
        auto fps = expectValue(Kind::Number, 0, "the frames per second");
        if (!fps) return std::nullopt;
        f.fps = fps->number;
        int optional = 0;  // columns, then gap
        while (at(Tok::Comma)) {
            next();
            if (peek().kind == Tok::Ident) {
                auto mode = keyword({"loop", "once"}, "expected loop or once");
                if (!mode) return std::nullopt;
                f.loop = *mode == "loop";
                break;
            }
            if (optional == 2) {
                error(peek(), "expected loop or once (frames() takes a count, fps, columns and gap)");
                return std::nullopt;
            }
            auto v = integerValue();
            if (!v) return std::nullopt;
            if (optional++ == 0) f.columns = static_cast<std::uint16_t>(std::clamp(*v, 0.f, kMaxFrameColumns));
            else {
                // An image's gap is in 1x units (see resolveSpec); a texture()'s in its pixels.
                const float gap = image->name == TextureName::Invalid ? std::round(*v * image->density) : *v;
                f.gap = static_cast<std::uint16_t>(std::clamp(gap, 0.f, kMaxFrameGap));
            }
        }
        if (!expect(Tok::RParen, "')' after frames(...)")) return std::nullopt;
        return image;
    }

    // A texture() name through options.resolveTextureName, once per name per parse.
    std::optional<TextureName> resolveTexture(const Token& where, const std::string& textureName) {
        if (!st_.options.resolveTextureName) {
            error(where, "texture() needs a texture resolver (none was given)");
            return std::nullopt;
        }
        auto it = st_.textureCache.find(textureName);
        if (it == st_.textureCache.end()) {
            std::optional<std::pair<TextureName, bool>> got;
            try {
                got = st_.options.resolveTextureName(textureName);
            } catch (...) {
                error(where, "texture resolver threw: " + describe(std::current_exception()));
            }
            it = st_.textureCache.emplace(textureName, got).first;
            if (got && (!got->second || got->first == TextureName::Invalid))
                diag(Severity::Warning, where, "unknown texture '" + clip(textureName) + "'");
        }
        if (!it->second) return std::nullopt;
        return it->second->first;
    }

    std::optional<ResolvedImage> resolveImage(const Token& where, const std::string& relative) {
        if (!st_.options.resolveImage) {
            error(where, "image() needs an image resolver (none was given)");
            return std::nullopt;
        }
        const std::string full = joinThemePath(path_, relative);
        if (auto outside = st_.outsideRoot(full)) {
            error(where, std::move(*outside));
            return std::nullopt;
        }
        auto it = st_.imageCache.find(full);
        if (it == st_.imageCache.end()) {
            st_.addFile(full);
            it = st_.imageCache.emplace(full, st_.options.resolveImage(full)).first;
        }
        if (!it->second) {
            error(where, "cannot load image '" + full + "'");
            return std::nullopt;
        }
        return it->second;
    }

    // -- Animations.

    // An easing name or cubic-bezier(x1, y1, x2, y2).
    std::optional<Easing> easing() {
        if (isCall("cubic-bezier")) {
            next();
            next();
            float p[4] = {};
            for (int k = 0; k < 4; ++k) {
                if (k > 0 && !expect(Tok::Comma, "',' (cubic-bezier takes x1, y1, x2, y2)")) return std::nullopt;
                const Token& t = peek();
                auto n = expectValue(Kind::Number, 0);
                if (!n) return std::nullopt;
                // As in CSS: x outside [0, 1] would make the curve not a function of time.
                if (k % 2 == 0 && !(n->number >= 0 && n->number <= 1)) {
                    error(t, "cubic-bezier x values must be from 0 to 1");
                    return std::nullopt;
                }
                p[k] = n->number;
            }
            if (!expect(Tok::RParen, "')' after cubic-bezier(x1, y1, x2, y2)")) return std::nullopt;
            return Easing::cubicBezier(p[0], p[1], p[2], p[3]);
        }
        const Token& t = peek();
        if (t.kind != Tok::Ident) {
            error(t, "expected an easing name");
            return std::nullopt;
        }
        auto e = easingNamed(t.text);
        if (!e) {
            error(t, "unknown easing '" + clip(t.text) + "'");
            return std::nullopt;
        }
        next();
        return e;
    }

    // An on-* value: an animation defined earlier (in this file or an import), or none (an
    // engaged null, which clears the trigger).
    std::optional<std::shared_ptr<const Animation>> animationReference() {
        const Token& t = peek();
        if (t.kind != Tok::Ident) {
            error(t, "expected an animation name or none");
            return std::nullopt;
        }
        next();
        if (t.text == "none") return std::shared_ptr<const Animation>{};
        auto it = st_.animations.find(t.text);
        if (it == st_.animations.end()) {
            error(t, "unknown animation '" + clip(t.text) + "'");
            return std::nullopt;
        }
        return it->second.animation;
    }

    // @prompts <family> { <control>: <skin value>; ... }
    // An unknown family skips the block; an unknown control skips its declaration and the rest
    // of the block still applies. In `keyboard` the controls are Shortcut key names.
    void promptsStatement() {
        next();
        const Token& fam = peek();
        if (fam.kind != Tok::Ident) {
            error(fam, "expected a prompt family after @prompts");
            skipStatement();
            return;
        }
        next();
        static constexpr std::pair<std::string_view, InputFamily> kFamilies[] = {
            {"keyboard", InputFamily::KeyboardMouse}, {"touch", InputFamily::Touch},
            {"xbox", InputFamily::Xbox},              {"playstation", InputFamily::PlayStation},
            {"nintendo", InputFamily::Nintendo},      {"gamepad", InputFamily::Gamepad}};
        std::optional<InputFamily> family;
        for (const auto& [name, f] : kFamilies)
            if (fam.text == name) family = f;
        if (!family) error(fam, "unknown prompt family '" + clip(fam.text) + "'");
        if (!expect(Tok::LBrace, "'{' after the prompt family")) {
            skipStatement();
            return;
        }
        if (!family) {
            skipBlock();
            return;
        }
        static constexpr std::pair<std::string_view, GamepadButton> kControls[] = {
            {"a", GamepadButton::A},
            {"b", GamepadButton::B},
            {"x", GamepadButton::X},
            {"y", GamepadButton::Y},
            {"dpad-up", GamepadButton::DPadUp},
            {"dpad-down", GamepadButton::DPadDown},
            {"dpad-left", GamepadButton::DPadLeft},
            {"dpad-right", GamepadButton::DPadRight},
            {"start", GamepadButton::Start},
            {"back", GamepadButton::Back},
            {"left-shoulder", GamepadButton::LeftShoulder},
            {"right-shoulder", GamepadButton::RightShoulder},
            {"left-stick", GamepadButton::LeftStick},
            {"right-stick", GamepadButton::RightStick},
            {"guide", GamepadButton::Guide},
            {"misc", GamepadButton::Misc},
            {"touchpad", GamepadButton::Touchpad},
            {"left-trigger", GamepadButton::LeftTrigger},
            {"right-trigger", GamepadButton::RightTrigger}};
        while (!st_.stop) {
            const Token& t = peek();
            if (t.kind == Tok::RBrace) {
                next();
                return;
            }
            if (t.kind == Tok::Semicolon) {
                next();
                continue;
            }
            if (t.kind == Tok::End) {
                error(t, "expected '}'");
                return;
            }
            if (t.kind != Tok::Ident && t.kind != Tok::String) {
                error(t, "expected a prompt control");
                skipBlock();
                return;
            }
            next();
            if (!expect(Tok::Colon, "':' after the prompt control")) {
                skipBlock();
                return;
            }
            State::PromptDef def;
            def.family = *family;
            bool known = false;
            if (*family == InputFamily::KeyboardMouse) {
                const auto sc = Shortcut::parse(t.text);
                if (sc && *sc == Shortcut{.key = sc->key}) {
                    def.isKey = true;
                    def.key = sc->key;
                    known = true;
                }
            } else {
                std::string lower = t.text;
                for (char& c : lower)
                    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                for (const auto& [name, b] : kControls) {
                    if (lower == name) {
                        def.button = b;
                        known = true;
                    }
                }
            }
            if (!known) {
                error(t, "unknown prompt control '" + clip(t.text) + "'");
                skipDeclaration();
                if (at(Tok::Semicolon)) next();
                continue;
            }
            std::optional<NineSlice> image;
            bool clear = false;
            if (!imageProperty(image, clear)) {
                skipBlock();
                return;
            }
            if (!endOfDeclaration()) {
                skipBlock();
                return;
            }
            if (image) {
                def.icon = std::move(*image);
                st_.prompts.push_back(std::move(def));
            }
        }
    }

    // @animation name { settings and keyframes }
    void animationStatement() {
        const Token& atTok = next();
        const Token& name = peek();
        if (name.kind != Tok::Ident) {
            error(name, "expected an animation name after @animation");
            skipStatement();
            return;
        }
        next();
        if (name.text == "none") {
            error(name, "'none' cannot name an animation (it clears a trigger)");
            skipStatement();
            return;
        }
        if (!expect(Tok::LBrace, "'{' after the animation name")) {
            skipStatement();
            return;
        }
        if (auto it = st_.animations.find(name.text); it != st_.animations.end()) {
            const AnimationDefinition& d = it->second;
            if (d.file != path_ || d.line != name.line || d.column != name.column)
                error(name, "animation '" + clip(name.text) + "' is already defined");
            // Else the same file inlined again: its first definition stands (rules hold it).
            skipBlock();
            return;
        }
        if (++st_.animationCount > kMaxAnimations) {
            if (st_.animationCount == kMaxAnimations + 1)
                error(atTok, "too many animations (more than " + std::to_string(kMaxAnimations) + ")");
            skipBlock();
            return;
        }

        Animation anim;
        anim.name = name.text;
        std::optional<float> duration;
        bool durationError = false;
        Easing ease{Ease::Smoothstep};
        AnimationDraft draft;
        while (!st_.stop) {
            const Token& t = peek();
            if (t.kind == Tok::RBrace) {
                next();
                break;
            }
            if (t.kind == Tok::Semicolon) {
                next();
                continue;
            }
            if (t.kind == Tok::End) {
                error(t, "expected '}'");
                break;
            }
            if (t.kind == Tok::Ident && peek(1).kind == Tok::Colon) {
                const std::size_t start = pos_;
                if (!animationSetting(anim, duration, durationError, ease) &&
                    (pos_ == start || toks_[pos_ - 1].kind != Tok::Semicolon))
                    skipDeclaration();
                continue;
            }
            keyframeBlock(draft);
        }
        if (!duration && !durationError) error(atTok, "an @animation needs a positive duration");

        const float seconds = duration.value_or(0.f);
        for (std::size_t p = 0; p < draft.properties.size() && !st_.keysCapped; ++p) {
            AnimationTrack track{.property = draft.properties[p].property, .custom = draft.properties[p].custom,
                                 .start = 0, .duration = seconds};
            for (const Keyframe& f : draft.keyframes) {
                for (const KeyValue& v : f.values) {
                    if (v.property != p) continue;
                    track.keys.push_back({.at = f.at, .value = v.value, .color = v.color, .ofSize = v.ofSize,
                                          .easing = f.ease.value_or(ease)});
                }
            }
            std::stable_sort(track.keys.begin(), track.keys.end(),
                             [](const AnimationKey& a, const AnimationKey& b) { return a.at < b.at; });
            // As in CSS, a property with no 0% (100%) key starts from (returns to) its value at
            // the start. (A track always has a written key, so it needs at most these two.)
            const bool needsStart = track.keys.empty() || track.keys.front().at > 0;
            const bool needsEnd = track.keys.empty() || track.keys.back().at < 1;
            if (!spendKeys(std::size_t{needsStart} + std::size_t{needsEnd}, atTok)) break;
            if (needsStart)
                track.keys.insert(track.keys.begin(), AnimationKey{.at = 0, .fromCurrent = true, .easing = ease});
            if (needsEnd) track.keys.push_back(AnimationKey{.at = 1, .fromCurrent = true, .easing = ease});
            detail::keyWrites.fetch_add(std::size_t{needsStart} + std::size_t{needsEnd}, std::memory_order_relaxed);
            anim.tracks.push_back(std::move(track));
        }
        anim.normalize();
        auto shared = std::make_shared<const Animation>(std::move(anim));
        // Registered even after an Error (which fails the parse anyway), so the rules naming it
        // do not report it unknown as well.
        st_.animations.emplace(name.text, AnimationDefinition{shared, path_, name.line, name.column});
        st_.animationOrder.push_back(std::move(shared));
    }

    // One `name: value` of an @animation. An unknown name warns and is skipped.
    bool animationSetting(Animation& anim, std::optional<float>& duration, bool& durationError, Easing& ease) {
        const Token& name = next();
        next();  // ':'
        const std::string& n = name.text;
        const Token& first = peek();
        if (n == "duration" || n == "delay" || n == "stagger") {
            // A bad duration reports its own Error, not also "needs a positive duration".
            if (n == "duration") durationError = true;
            auto v = expectValue(Kind::Number, 0);
            if (!v) return false;
            if (n == "duration") {
                if (!(v->number > 0)) {
                    error(first, "an @animation needs a positive duration");
                    return false;
                }
                durationError = false;
                duration = v->number;
            } else {
                if (v->number < 0) {
                    error(first, n + " cannot be negative");
                    return false;
                }
                (n == "delay" ? anim.delay : anim.stagger) = v->number;
            }
        } else if (n == "repeat") {
            static constexpr const char* kRepeat = "a whole number from 0 to 1000000, or infinite";
            auto v = expectValue(std::nullopt, 0, kRepeat);
            if (!v) return false;
            if (v->kind == Kind::Ident && v->text == "infinite") {
                anim.repeat = -1;
            } else if (v->kind == Kind::Number && v->number >= 0 && v->number <= 1e6f &&
                       static_cast<float>(static_cast<int>(v->number)) == v->number) {
                anim.repeat = static_cast<int>(v->number);
            } else {
                error(first, std::string("expected ") + kRepeat);
                return false;
            }
        } else if (n == "yoyo") {
            auto v = expectValue(std::nullopt, 0, "true or false");
            if (!v) return false;
            if (v->kind != Kind::Ident || (v->text != "true" && v->text != "false")) {
                error(first, "expected true or false");
                return false;
            }
            anim.yoyo = v->text == "true";
        } else if (n == "fill") {
            auto v = expectValue(std::nullopt, 0, "hold or revert");
            if (!v) return false;
            if (v->kind != Kind::Ident || (v->text != "hold" && v->text != "revert")) {
                error(first, "expected hold or revert");
                return false;
            }
            anim.fill = v->text == "hold" ? AnimFill::Hold : AnimFill::Revert;
        } else if (n == "ease") {
            auto e = easing();
            if (!e) return false;
            ease = *e;
        } else if (isKeyframeProperty(n)) {
            error(name, "'" + clip(n) + "' goes inside a keyframe (a from, to or percent block)");
            skipDeclaration();
            return true;
        } else {
            diag(Severity::Warning, name, "unknown animation setting '" + clip(n) + "'");
            skipDeclaration();
            return true;
        }
        return endOfDeclaration();
    }

    static bool isKeyframeProperty(std::string_view n) {
        for (std::string_view k : {"translate", "translate-x", "translate-y", "scale", "scale-x", "scale-y", "rotate",
                                   "origin", "opacity", "background", "color", "border-color", "radius",
                                   "effect-amount", "spread-radius", "spread-strength", "deform-amplitude",
                                   "deform-phase", "backdrop-radius", "effect-color", "skin-tint", "skin-frame"})
            if (n == k) return true;
        return (n.size() > 2 && n.starts_with("x-")) || n.starts_with(kShaderParamPrefix);
    }

    // Takes n keys from the parse's budget; past it, reports one Error (for the whole parse)
    // and takes nothing.
    bool spendKeys(std::size_t n, const Token& where) {
        if (st_.keysCapped) return false;
        if (n > kMaxAnimationKeys - st_.animationKeys) {
            error(where, "too many animation keys (more than " + std::to_string(kMaxAnimationKeys) + ")");
            st_.keysCapped = true;
            return false;
        }
        st_.animationKeys += n;
        return true;
    }

    // After a bad keyframe selector: skips to the end of its block (or to the ';' or '}' that
    // shows there is none).
    void skipKeyframe() {
        while (!at(Tok::End) && !at(Tok::RBrace)) {
            const Tok k = next().kind;
            if (k == Tok::Semicolon) return;
            if (k == Tok::LBrace) {
                skipBlock();
                return;
            }
        }
    }

    // offset[, offset...] { declarations }
    void keyframeBlock(AnimationDraft& draft) {
        std::vector<std::size_t> frames;  // distinct keyframe indices
        std::size_t listed = 0;
        while (true) {
            const Token& t = peek();
            std::optional<float> offset;
            if (t.kind == Tok::Percent && t.number >= 0 && t.number <= 1) offset = t.number + 0.f;  // -0% is 0
            else if (t.kind == Tok::Ident && t.text == "from") offset = 0.f;
            else if (t.kind == Tok::Ident && t.text == "to") offset = 1.f;
            if (!offset) {
                error(t, "a keyframe must be a percent from 0% to 100%, 'from' or 'to'");
                skipKeyframe();
                return;
            }
            if (++listed > kMaxKeyframes) {
                error(t, "a keyframe list names more than " + std::to_string(kMaxKeyframes) + " offsets");
                skipKeyframe();
                return;
            }
            auto it = std::find_if(draft.keyframes.begin(), draft.keyframes.end(),
                                   [&](const Keyframe& f) { return f.at == *offset; });
            if (it == draft.keyframes.end()) {
                if (draft.keyframes.size() >= kMaxKeyframes) {
                    if (!draft.keyframesCapped)
                        error(t, "an @animation has too many keyframes (more than " + std::to_string(kMaxKeyframes) + ")");
                    draft.keyframesCapped = true;
                    skipKeyframe();
                    return;
                }
                draft.keyframes.push_back({.at = *offset});
                it = draft.keyframes.end() - 1;
            }
            const auto index = static_cast<std::size_t>(it - draft.keyframes.begin());
            if (std::find(frames.begin(), frames.end(), index) == frames.end()) frames.push_back(index);
            next();
            if (at(Tok::LBrace)) break;
            if (!expect(Tok::Comma, "',' or '{' after a keyframe offset")) {
                skipKeyframe();
                return;
            }
        }
        next();  // '{'
        while (!st_.stop) {
            const Token& t = peek();
            if (t.kind == Tok::RBrace) {
                next();
                return;
            }
            if (t.kind == Tok::Semicolon) {
                next();
                continue;
            }
            if (t.kind == Tok::End) {
                error(t, "expected '}'");
                return;
            }
            const std::size_t start = pos_;
            if (!keyframeDeclaration(draft, frames) && (pos_ == start || toks_[pos_ - 1].kind != Tok::Semicolon))
                skipDeclaration();
        }
    }

    // A number, or (when percentOk) a percent (already a fraction). Reports "expected a number".
    std::optional<Value> animatedNumber(bool percentOk) {
        const Token& t = peek();
        auto v = expectValue(std::nullopt, 0, "a number");
        if (!v) return std::nullopt;
        if (v->kind == Kind::Number || (percentOk && v->kind == Kind::Percent)) return v;
        error(t, "expected a number");
        return std::nullopt;
    }

    bool atDeclarationEnd() const { return at(Tok::Semicolon) || at(Tok::RBrace) || at(Tok::End); }

    // One keyframe property, written to every keyframe the block's selector names.
    bool keyframeDeclaration(AnimationDraft& draft, const std::vector<std::size_t>& frames) {
        const Token& name = peek();
        if (name.kind != Tok::Ident) {
            error(name, "expected a property name");
            return false;
        }
        next();
        if (!expect(Tok::Colon, "':' after the property name")) return false;
        const std::string& n = name.text;

        // The values to write once the whole declaration has parsed.
        struct Pending {
            AnimatedProperty property;
            KeyValue value;
        };
        std::vector<Pending> out;
        auto number = [&](AnimProperty p, bool percentOk, std::string custom = {}) {
            auto v = animatedNumber(percentOk);
            if (!v) return false;
            out.push_back({{p, std::move(custom)}, {.value = v->number}});
            return true;
        };
        // A translation: layout units, or a percent of the own size.
        auto length = [&](AnimProperty p) {
            auto v = animatedNumber(true);
            if (!v) return false;
            out.push_back({{p}, {.value = v->number, .ofSize = v->kind == Kind::Percent}});
            return true;
        };

        if (n == "ease") {
            auto e = easing();
            if (!e) return false;
            if (!endOfDeclaration()) return false;
            for (std::size_t f : frames) draft.keyframes[f].ease = *e;
            return true;
        }
        if (n == "translate") {
            if (!length(AnimProperty::TranslateX) || !length(AnimProperty::TranslateY)) return false;
        } else if (n == "translate-x" || n == "translate-y") {
            if (!length(n == "translate-x" ? AnimProperty::TranslateX : AnimProperty::TranslateY)) return false;
        } else if (n == "scale") {
            auto sx = animatedNumber(false);
            if (!sx) return false;
            float sy = sx->number;
            if (!atDeclarationEnd()) {
                auto v = animatedNumber(false);
                if (!v) return false;
                sy = v->number;
            }
            out.push_back({{AnimProperty::ScaleX}, {.value = sx->number}});
            out.push_back({{AnimProperty::ScaleY}, {.value = sy}});
        } else if (n == "scale-x" || n == "scale-y" || n == "rotate" || n == "radius") {
            const AnimProperty p = n == "scale-x" ? AnimProperty::ScaleX
                                   : n == "scale-y" ? AnimProperty::ScaleY
                                   : n == "rotate"  ? AnimProperty::Rotate
                                                    : AnimProperty::Radius;
            if (!number(p, false)) return false;
        } else if (n == "origin") {
            if (!number(AnimProperty::OriginX, true) || !number(AnimProperty::OriginY, true)) return false;
        } else if (n == "opacity") {
            if (!number(AnimProperty::Opacity, true)) return false;
        } else if (n == "background" || n == "color" || n == "border-color") {
            const Token& first = peek();
            auto v = colorOrMix();
            if (!v) return false;
            if (v->kind == Kind::RelativeMix) {
                error(first, "a relative mix() cannot be animated");
                return false;
            }
            const AnimProperty p = n == "background" ? AnimProperty::Background
                                   : n == "color"    ? AnimProperty::Foreground
                                                     : AnimProperty::BorderColor;
            out.push_back({{p}, {.color = v->color}});
        } else if (n.size() > 2 && n.starts_with("x-")) {
            if (!number(AnimProperty::Custom, false, n.substr(2))) return false;
        } else if (n == "effect-amount") {
            if (!number(AnimProperty::EffectAmount, true)) return false;
        } else if (n == "spread-radius" || n == "spread-strength" || n == "deform-amplitude" ||
                   n == "deform-phase" || n == "backdrop-radius") {
            const AnimProperty p = n == "spread-radius"      ? AnimProperty::SpreadRadius
                                   : n == "spread-strength"  ? AnimProperty::SpreadStrength
                                   : n == "deform-amplitude" ? AnimProperty::DeformAmplitude
                                   : n == "deform-phase"     ? AnimProperty::DeformPhase
                                                             : AnimProperty::BackdropRadius;
            if (!number(p, false)) return false;
        } else if (n == "effect-color" || n == "skin-tint") {
            auto v = expectValue(Kind::Color, 0);
            if (!v) return false;
            out.push_back({{n == "skin-tint" ? AnimProperty::SkinTint : AnimProperty::EffectColor}, {.color = v->color}});
        } else if (n == "skin-frame") {
            if (!number(AnimProperty::SkinFrame, false)) return false;
        } else if (n.starts_with(kShaderParamPrefix) &&
                   detail::shaderParamIndex(std::string_view(n).substr(kShaderParamPrefix.size()))) {
            if (!number(AnimProperty::ShaderParam, false, n.substr(kShaderParamPrefix.size()))) return false;
        } else if (n.starts_with(kShaderParamPrefix)) {
            diag(Severity::Warning, name,
                 "unknown animation property '" + clip(n) + "' (shader-param-<n> takes n from 0 to 15)");
            skipDeclaration();
            return true;
        } else {
            diag(Severity::Warning, name, "unknown animation property '" + clip(n) + "'");
            skipDeclaration();
            return true;
        }
        if (!endOfDeclaration()) return false;

        // Checked before anything is written, so a declaration applies whole or not at all: the
        // properties it adds against the cap, then the keys it creates against the budget.
        std::size_t newProperties = 0, newKeys = 0;
        for (const Pending& pending : out) {
            auto p = std::find(draft.properties.begin(), draft.properties.end(), pending.property);
            if (p == draft.properties.end()) {
                ++newProperties;
                newKeys += frames.size();
                continue;
            }
            const auto index = static_cast<std::size_t>(p - draft.properties.begin());
            for (std::size_t f : frames) {
                const auto& values = draft.keyframes[f].values;
                newKeys += std::none_of(values.begin(), values.end(),
                                        [&](const KeyValue& kv) { return kv.property == index; });
            }
        }
        if (draft.properties.size() + newProperties > kMaxAnimatedProperties) {
            if (!draft.propertiesCapped)
                error(name, "an @animation animates too many properties (more than " +
                                std::to_string(kMaxAnimatedProperties) + ")");
            draft.propertiesCapped = true;
            return false;
        }
        if (!spendKeys(newKeys, name)) return false;

        for (Pending& pending : out) {
            auto p = std::find(draft.properties.begin(), draft.properties.end(), pending.property);
            if (p == draft.properties.end()) {
                draft.properties.push_back(std::move(pending.property));
                p = draft.properties.end() - 1;
            }
            pending.value.property = static_cast<std::size_t>(p - draft.properties.begin());
            for (std::size_t f : frames) {
                auto& values = draft.keyframes[f].values;
                auto old = std::find_if(values.begin(), values.end(),
                                        [&](const KeyValue& kv) { return kv.property == pending.value.property; });
                if (old != values.end()) *old = pending.value;
                else values.push_back(pending.value);
            }
            detail::keyWrites.fetch_add(frames.size(), std::memory_order_relaxed);
        }
        return true;
    }

    // -- Values.
    static bool startsValue(const Token& t) {
        switch (t.kind) {
            case Tok::Number: case Tok::Percent: case Tok::Hash: case Tok::String:
            case Tok::Ident: case Tok::Ref: case Tok::Density:
                return true;
            default:
                return false;
        }
    }

    // A value of kind `want` (any kind when nullopt). Reports "expected <what>" at the token.
    std::optional<Value> expectValue(std::optional<Kind> want, int depth, const char* what = nullptr) {
        const Token& t = peek();
        std::string expected = std::string("expected ") + (what ? what : want ? kindName(*want) : "a value");
        if (!startsValue(t)) {
            error(t, expected);
            return std::nullopt;
        }
        auto v = anyValue(depth);
        if (!v) return std::nullopt;
        if (want && v->kind != *want) {
            if (*want == Kind::Color && v->kind == Kind::RelativeMix)
                error(t, "a relative mix(colour, percentage) is not a colour here; give mix() three arguments");
            else
                error(t, expected);
            return std::nullopt;
        }
        return v;
    }

    // A colour, or a relative mix (for the colour properties).
    std::optional<Value> colorOrMix() {
        const Token& t = peek();
        auto v = expectValue(std::nullopt, 0, "a colour");
        if (!v) return std::nullopt;
        if (v->kind != Kind::Color && v->kind != Kind::RelativeMix) {
            error(t, "expected a colour");
            return std::nullopt;
        }
        return v;
    }

    std::optional<Value> anyValue(int depth) {
        const Token& t = peek();
        if (!startsValue(t)) {
            error(t, "expected a value");
            return std::nullopt;
        }
        switch (t.kind) {
            case Tok::Number: next(); return numberValue(t.number);
            case Tok::Percent: next(); return Value{.kind = Kind::Percent, .number = t.number};
            case Tok::String: next(); return Value{.kind = Kind::String, .text = t.text};
            case Tok::Density:
                error(t, "a density (2x) is only allowed in image(), texture() and image-set()");
                return std::nullopt;
            case Tok::Hash: {
                auto c = parseHex(t.text);
                if (!c) {
                    error(t, "invalid colour '#" + clip(t.text) + "' (use #RGB, #RGBA, #RRGGBB or #RRGGBBAA)");
                    return std::nullopt;
                }
                next();
                return colorValue(*c);
            }
            case Tok::Ref: {
                auto it = st_.scope.find(t.text);
                if (it == st_.scope.end()) {
                    // After an @tokens error the token may be one whose definition failed:
                    // that Error already fails the parse, so this one would only be noise.
                    if (!st_.tokensError) error(t, "unknown token '$" + clip(t.text) + "'");
                    return std::nullopt;
                }
                next();
                return it->second;
            }
            default: break;
        }
        // An identifier: a colour name, a function call, or a bare name.
        if (peek(1).kind == Tok::LParen && !peek(1).spaceBefore) {
            if (t.text == "mix" || t.text == "alpha") return colorFunction(depth);
            if (isImageFunction(t.text))
                error(t, t.text + "() is only allowed in skin, mark and focus-ring-skin values");
            else
                error(t, "unknown function '" + clip(t.text) + "()' (mix and alpha are colour functions)");
            return std::nullopt;
        }
        next();
        if (t.text == "white") return colorValue({255, 255, 255, 255});
        if (t.text == "black") return colorValue({0, 0, 0, 255});
        if (t.text == "transparent") return colorValue({0, 0, 0, 0});
        return Value{.kind = Kind::Ident, .text = t.text};
    }

    // mix(a, b, p%) | mix(c, p%) (relative) | alpha(c, p%).
    std::optional<Value> colorFunction(int depth) {
        const Token& name = peek();
        if (depth >= kMaxFunctionNesting) {
            error(name, "colour functions nest too deeply");
            return std::nullopt;
        }
        next();
        next();
        auto a = expectValue(Kind::Color, depth + 1);
        if (!a || !expect(Tok::Comma, "','")) return std::nullopt;
        if (name.text == "alpha") {
            auto p = expectValue(Kind::Percent, depth + 1);
            if (!p || !expect(Tok::RParen, "')'")) return std::nullopt;
            return colorValue(a->color.withAlpha(p->number));
        }
        const Token& second = peek();
        auto b = expectValue(std::nullopt, depth + 1, "a colour or a percentage");
        if (!b) return std::nullopt;
        if (b->kind == Kind::Percent) {
            if (!expect(Tok::RParen, "')'")) return std::nullopt;
            return Value{.kind = Kind::RelativeMix, .mix = ColorMix{a->color, b->number}};
        }
        if (b->kind != Kind::Color) {
            error(second, b->kind == Kind::RelativeMix
                              ? "a relative mix(colour, percentage) is not a colour here; give mix() three arguments"
                              : "expected a colour or a percentage");
            return std::nullopt;
        }
        if (!expect(Tok::Comma, "','")) return std::nullopt;
        auto p = expectValue(Kind::Percent, depth + 1);
        if (!p || !expect(Tok::RParen, "')'")) return std::nullopt;
        return colorValue(lerp(a->color, b->color, p->number));
    }

    State& st_;
    std::string path_;
    std::vector<Token> toks_;
    std::size_t pos_ = 0;
    bool root_;
    std::uint8_t effectSlots_ = 0;  // the effect slots the current rule has set (k*Slot bits)
};

// A path in angle brackets ("<memory>") names no file.
bool namesFile(std::string_view path) {
    return !path.empty() && !(path.front() == '<' && path.back() == '>');
}

}  // namespace

std::string ThemeDiagnostic::format() const {
    const std::string where = line > 0 ? file + ":" + std::to_string(line) + ":" + std::to_string(column) : file;
    return where + (severity == Severity::Error ? ": error: " : ": warning: ") + message;
}

bool ThemeParseResult::ok() const {
    for (const auto& d : diagnostics)
        if (d.severity == ThemeDiagnostic::Severity::Error) return false;
    return true;
}

namespace {

// Drops "." segments and lets ".." remove the segment before it. The root (a drive "X:" and/or
// leading separators) is kept; a ".." with nothing before it is dropped after a separator root
// and kept otherwise (a relative path, or a drive-relative "X:.."). Kept segments keep the
// separator that preceded them; an empty result is ".".
std::string normalisePath(std::string_view p) {
    std::size_t i = 0;
    if (p.size() >= 2 && isAlpha(p[0]) && p[1] == ':') i = 2;
    const std::size_t drive = i;
    while (i < p.size() && isSeparator(p[i])) ++i;
    const std::string_view root = p.substr(0, i);
    const bool anchored = i > drive;  // a separator root: nothing is above it
    struct Segment {
        char separator;  // the one before it (unused for the first)
        std::string_view name;
    };
    std::vector<Segment> kept;
    char separator = '/';
    while (i <= p.size()) {
        std::size_t end = i;
        while (end < p.size() && !isSeparator(p[end])) ++end;
        const std::string_view name = p.substr(i, end - i);
        const bool last = end >= p.size();
        if (name == "..") {
            if (!kept.empty() && kept.back().name != "..") kept.pop_back();
            else if (!anchored) kept.push_back({separator, name});
        } else if (name != "." && !(name.empty() && last)) {
            kept.push_back({separator, name});
        }
        if (last) break;
        separator = p[end];
        i = end + 1;
    }
    std::string out(root);
    for (std::size_t k = 0; k < kept.size(); ++k) {
        if (k > 0) out += kept[k].separator;
        out += kept[k].name;
    }
    return out.empty() ? std::string(".") : out;
}

}  // namespace

std::string joinThemePath(std::string_view baseFile, std::string_view relative) {
    const bool absolute =
        !relative.empty() && (isSeparator(relative[0]) || (relative.size() >= 2 && isAlpha(relative[0]) &&
                                                            relative[1] == ':'));
    if (absolute) return normalisePath(relative);
    const std::size_t slash = baseFile.find_last_of("/\\");
    if (slash == std::string_view::npos) return normalisePath(relative);
    return normalisePath(std::string(baseFile.substr(0, slash + 1)) + std::string(relative));
}

ThemeParseResult parseTheme(std::string_view source, const ThemeParseOptions& options) {
    State st(options);
    if (namesFile(options.path)) st.addFile(options.path);
    st.importStack.push_back(options.path);
    FileParser(st, options.path, source, true).run();

    ThemeParseResult result = std::move(st.result);
    if (!st.hasError) {
        // @base dark/light/editor-*: the built-in rules come from the final tokens, before the file's.
        result.theme = st.base == Base::None ? std::make_shared<Theme>(st.tokens) : themes::fromTokens(st.tokens);
        for (auto& [sel, patch] : st.rules) result.theme->rule(std::move(sel), std::move(patch));
        for (auto& a : st.animationOrder) result.theme->setAnimation(std::move(a));
        for (auto& d : st.prompts) {
            if (d.isKey) result.theme->setPromptIcon(d.key, std::move(d.icon));
            else result.theme->setPromptIcon(d.family, d.button, std::move(d.icon));
        }
    }
    return result;
}

}  // namespace wb
