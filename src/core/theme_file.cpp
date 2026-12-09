#include "widgetbox/theme_file.hpp"

#include <cmath>
#include <cstdint>
#include <exception>
#include <expected>
#include <fstream>
#include <ios>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

// The one piece of OS code in core: the regular-file check (std::filesystem is not available on
// every target, see the global constraints).
#include <sys/stat.h>
#include <sys/types.h>

namespace wb {

namespace {

constexpr double kDefaultPollSeconds = 0.25;

constexpr std::uint64_t kFnvOffset = 14695981039346656037ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

std::uint64_t fnv1a(std::string_view bytes, std::uint64_t h = kFnvOffset) {
    for (const char c : bytes) {
        h ^= static_cast<unsigned char>(c);
        h *= kFnvPrime;
    }
    return h;
}

std::optional<std::uint64_t> hashOf(const std::optional<std::string>& bytes) {
    if (!bytes) return std::nullopt;
    return fnv1a(*bytes);
}

std::span<const std::byte> asBytes(const std::string& s) { return std::as_bytes(std::span(s.data(), s.size())); }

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

// Calls `read`; an exception counts as an unreadable file and its text goes to `problem`.
std::optional<std::string> readCaught(const FileReader& read, const std::string& path, std::string& problem) {
    try {
        return read(path);
    } catch (...) {
        problem = describe(std::current_exception());
        return std::nullopt;
    }
}

// Whether decodeImage reads these bytes as SVG: the first byte after an optional UTF-8 byte order
// mark and white space is '<' (image.hpp).
bool looksLikeSvg(std::string_view bytes) {
    std::size_t i = bytes.starts_with("\xEF\xBB\xBF") ? 3 : 0;
    while (i < bytes.size() && (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' || bytes[i] == '\n')) ++i;
    return i < bytes.size() && bytes[i] == '<';
}

// A problem with a whole file: no line or column.
ThemeDiagnostic fileDiagnostic(ThemeDiagnostic::Severity severity, const std::string& file, std::string message) {
    return {severity, file, 0, 0, std::move(message)};
}

}  // namespace

namespace {

#ifdef _WIN32
// UTF-8 to UTF-16 for the Windows wide-character file APIs. A malformed sequence becomes U+FFFD,
// which names no file the caller meant.
std::wstring widen(std::string_view utf8) {
    std::wstring out;
    out.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto c = static_cast<unsigned char>(utf8[i]);
        std::uint32_t cp = 0xFFFD;
        std::size_t len = 1;
        if (c < 0x80) {
            cp = c;
        } else if (c >= 0xC2 && c <= 0xF4) {
            len = c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
            std::uint32_t v = c & (c < 0xE0 ? 0x1Fu : c < 0xF0 ? 0x0Fu : 0x07u);
            bool good = i + len <= utf8.size();
            for (std::size_t k = 1; good && k < len; ++k) {
                const auto cc = static_cast<unsigned char>(utf8[i + k]);
                good = (cc & 0xC0u) == 0x80u;
                v = (v << 6) | (cc & 0x3Fu);
            }
            const std::uint32_t min = len == 2 ? 0x80 : len == 3 ? 0x800 : 0x10000;
            if (good && v >= min && v <= 0x10FFFF && !(v >= 0xD800 && v <= 0xDFFF)) cp = v;
            else len = 1;
        }
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out += static_cast<wchar_t>(0xD800 + (cp >> 10));
            out += static_cast<wchar_t>(0xDC00 + (cp & 0x3FF));
        } else {
            out += static_cast<wchar_t>(cp);
        }
        i += len;
    }
    return out;
}
#endif

// Whether `path` (UTF-8) names a regular file, following symbolic links. Checked before opening,
// so a FIFO (whose open blocks until a writer comes), a device such as /dev/zero (endless) or a
// directory is never opened.
bool isRegularFile(const std::string& path) {
#ifdef _WIN32
    struct _stat64 st{};
    return _wstat64(widen(path).c_str(), &st) == 0 && (st.st_mode & _S_IFMT) == _S_IFREG;
#else
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
#endif
}

}  // namespace

std::optional<std::string> readFileBytes(const std::string& path, std::size_t maxBytes) {
    if (!isRegularFile(path)) return std::nullopt;
#ifdef _WIN32
    std::ifstream in(widen(path).c_str(), std::ios::binary);
#else
    std::ifstream in(path, std::ios::binary);
#endif
    if (!in) return std::nullopt;
    // Read in chunks: never size a buffer from a seek offset (a sparse file claims its whole
    // size, and /proc files report 0). Past maxBytes the file counts as unreadable.
    std::string bytes;
    char buffer[64 * 1024];
    for (;;) {
        in.read(buffer, sizeof buffer);
        const auto n = static_cast<std::size_t>(in.gcount());
        if (n > maxBytes - bytes.size()) return std::nullopt;
        bytes.append(buffer, n);
        if (!in) break;
    }
    if (in.bad() || !in.eof()) return std::nullopt;
    return bytes;
}

ThemeFile::ThemeFile(Context& ctx, std::string path, ThemeFileOptions options)
    : ctx_(ctx),
      path_(std::move(path)),
      options_(std::move(options)),
      // The fallback while the first parse fails; a successful parse assigns over it.
      theme_(std::make_shared<Theme>(*themes::dark())) {
    if (!options_.read) {
        options_.read = [cap = options_.maxFileBytes](const std::string& p) { return readFileBytes(p, cap); };
    } else {
        // A custom reader's result past the cap is unreadable too.
        options_.read = [inner = std::move(options_.read),
                         cap = options_.maxFileBytes](const std::string& p) -> std::optional<std::string> {
            std::optional<std::string> bytes = inner(p);
            if (bytes && bytes->size() > cap) return std::nullopt;
            return bytes;
        };
    }
    if (!(options_.pollSeconds > 0) || !std::isfinite(options_.pollSeconds)) options_.pollSeconds = kDefaultPollSeconds;
    parse({}, true);
    // Re-rasterises at a new largest window scale (emitted inside update(), before styles).
    scaleConnection_ = ctx_.windowScalesChanged.connect([this] {
        if (scaleDependent_ && ctx_.largestWindowScale() != parsedScale_) reload();
    });
    // After the parse: if it throws, no timer captures this half-built object.
    if (options_.watch) armPoll();
}

ThemeFile::~ThemeFile() {
    *alive_ = false;
    ctx_.cancelTimer(pollTimer_);
    ctx_.cancelTimer(retireTimer_);
    // textures_ and retired_ destroy their textures as members.
}

void ThemeFile::armPoll() {
    pollTimer_ = ctx_.addTimer(options_.pollSeconds, [this] {
        // Re-armed first: a throwing poll keeps watching, and a poll whose callbacks destroy this
        // ThemeFile cancels the new timer in the destructor.
        armPoll();
        poll();
    });
}

bool ThemeFile::reload() {
    pending_.reset();
    return parse({}, false);
}

bool ThemeFile::poll() {
    // Only a poll that may parse (a change is pending) keeps the bytes it read.
    const bool mayParse = pending_.has_value();
    Snapshot snapshot;
    Hashes now;
    for (const auto& entry : watched_) {
        // A reader that throws reads as a missing file here; the parse it leads to reports it.
        std::string problem;
        std::optional<std::string> bytes = readCaught(options_.read, entry.first, problem);
        now.emplace(entry.first, hashOf(bytes));
        if (mayParse) snapshot.emplace(entry.first, std::move(bytes));
    }
    if (now == watched_) {
        pending_.reset();
        return false;
    }
    if (pending_ && *pending_ == now) {
        pending_.reset();
        // Exactly the bytes this poll hashed: a file rewritten since is a new change.
        return parse(std::move(snapshot), false);
    }
    pending_ = std::move(now);
    return false;
}

bool ThemeFile::parse(Snapshot snapshot, bool initial) {
    // Every file this parse reads, each once: from the snapshot when it has it, else fresh.
    // std::map keeps references to its values valid across inserts.
    // A callback that throws (read, imageLoader, loadFont) is an Error, never an exception out of
    // parse(): from the poll timer it would escape Context::update() on every poll.
    constexpr auto Error = ThemeDiagnostic::Severity::Error;
    constexpr auto Warning = ThemeDiagnostic::Severity::Warning;
    std::vector<ThemeDiagnostic> thrown;
    Snapshot reads;
    const auto read = [&](const std::string& p) -> const std::optional<std::string>& {
        if (auto it = reads.find(p); it != reads.end()) return it->second;
        if (auto it = snapshot.find(p); it != snapshot.end()) return reads.insert(snapshot.extract(it)).position->second;
        std::string problem;
        std::optional<std::string> bytes = readCaught(options_.read, p, problem);
        if (!problem.empty()) thrown.push_back(fileDiagnostic(Error, p, "reading '" + p + "' threw: " + problem));
        return reads.emplace(p, std::move(bytes)).first->second;
    };

    std::vector<ImageAsset> created;
    ThemeParseResult result;
    const float scale = ctx_.largestWindowScale();
    bool usedScale = false;
    if (const std::optional<std::string>& root = read(path_)) {
        ThemeParseOptions po;
        po.path = path_;
        po.root = options_.root;
        po.read = [&](const std::string& p) { return read(p); };
        po.resolveShader = [this](std::string_view name) { return ctx_.shaderByName(name); };
        // Asked once per name per parse, so a reload asks the host again. Context's own resolver
        // throwing reaches the parser, which reports it.
        po.resolveTextureName = [this](std::string_view name) { return ctx_.resolveTextureName(name); };
        po.imageScale = scale;
        po.resolveImage = [&](const std::string& p) -> std::optional<ResolvedImage> {
            // Read (and so hashed and watched) even when a host loader decodes it.
            const std::optional<std::string>& bytes = read(p);
            try {
                std::optional<DecodedImage> img;
                float density = 1.f;
                if (options_.imageLoader) {
                    // The host loader is asked at the parse's scale, so its images (an SVG it
                    // rasterises) may depend on it: a scale change parses again.
                    usedScale = true;
                    std::expected<LoadedImage, std::string> loaded = options_.imageLoader(ImageRequest{p, scale});
                    if (!loaded) {
                        thrown.push_back(fileDiagnostic(Error, p, "loading image '" + p + "': " + loaded.error()));
                        return std::nullopt;
                    }
                    img = std::move(loaded->image);
                    density = loaded->density;
                } else if (bytes) {
                    // An SVG is rasterised at the parse's scale, so it draws at its own density.
                    const bool isSvg = looksLikeSvg(*bytes);
                    density = isSvg ? scale : 1.f;
                    img = decodeImage(asBytes(*bytes), density);
                    usedScale = usedScale || (img && isSvg);
                }
                if (!img) return std::nullopt;
                if (!(std::isfinite(density) && density > 0)) density = 1.f;
                ImageAsset asset(ctx_, *img, density);
                if (!asset) return std::nullopt;
                // Context::trimMemory may drop the CPU copy: the same path, read and decoded the
                // same way, gives it back (a host loader's image through the loader).
                ctx_.setTextureReloader(
                    asset.texture(), [reader = options_.read, loader = options_.imageLoader, imagePath = p,
                                      svgScale = density, requestScale = scale]() -> std::optional<std::vector<std::byte>> {
                        std::optional<DecodedImage> again;
                        if (loader) {
                            if (std::expected<LoadedImage, std::string> loaded = loader(ImageRequest{imagePath, requestScale}))
                                again = std::move(loaded->image);
                        } else if (const std::optional<std::string> fresh = reader(imagePath))
                            again = decodeImage(asBytes(*fresh), svgScale);
                        if (!again) return std::nullopt;
                        return std::move(again->rgba);
                    });
                const ResolvedImage resolved{asset.texture(), asset.pixelSize(), density};
                created.push_back(std::move(asset));
                return resolved;
            } catch (...) {
                thrown.push_back(fileDiagnostic(Error, p, "loading image '" + p +
                                                              "' threw: " + describe(std::current_exception())));
                return std::nullopt;
            }
        };
        result = parseTheme(*root, po);
    } else {
        result.files.push_back(path_);
        result.diagnostics.push_back(fileDiagnostic(Error, path_, "cannot read '" + path_ + "'"));
    }
    for (ThemeDiagnostic& d : thrown) result.diagnostics.push_back(std::move(d));
    thrown.clear();

    // Font diagnostics point at the @font's path in the theme file and name the font file.
    const auto fontDiagnostic = [&](ThemeDiagnostic::Severity severity, const ThemeFontRef& font, std::string message) {
        result.diagnostics.push_back({severity, font.file, font.line, font.column, std::move(message)});
    };
    if (result.ok()) {
        for (const ThemeFontRef& font : result.fonts) {
            const std::string quoted = "'" + font.path + "'";
            if (!options_.loadFont) {
                fontDiagnostic(Warning, font, "fonts need a loader: " + quoted + " is not loaded");
                continue;
            }
            const std::optional<std::string>& bytes = read(font.path);
            const auto key = std::pair(font.family, font.path);
            if (auto it = fonts_.find(key); it != fonts_.end()) {
                if (!bytes)
                    fontDiagnostic(Warning, font, "cannot read font file " + quoted);
                else if (it->second.hash != hashOf(bytes))
                    fontDiagnostic(Warning, font,
                                   "font file " + quoted + " changed: font files are not reloaded; restart to apply");
                else if (it->second.warning)
                    fontDiagnostic(Warning, font, *it->second.warning);  // still not registered
                continue;
            }
            if (!bytes) {
                // Not registered: a later parse tries again.
                fontDiagnostic(Warning, font, "cannot read font file " + quoted);
                continue;
            }
            std::optional<std::string> warning;
            try {
                // A message is a Warning; the font still counts as tried, so it is not retried, and
                // later parses of the same file repeat the Warning.
                warning = options_.loadFont(font, asBytes(*bytes));
            } catch (...) {
                // Not registered either; the theme is not applied (an Error).
                fontDiagnostic(Error, font,
                               "font file " + quoted + ": the font loader threw: " + describe(std::current_exception()));
                continue;
            }
            if (warning) fontDiagnostic(Warning, font, *warning);
            fonts_.emplace(key, FontRecord{hashOf(bytes), std::move(warning)});
        }
    }
    // A read that threw while checking the fonts.
    for (ThemeDiagnostic& d : thrown) result.diagnostics.push_back(std::move(d));
    const bool applied = result.ok();
    if (!applied) {
        // Keep watching the last good files too, so a fix to either set is seen.
        for (const std::string& p : lastGood_) read(p);
    }

    Hashes hashes;
    std::uint64_t contentKey = kFnvOffset;
    for (const auto& [p, bytes] : reads) {
        const std::optional<std::uint64_t> h = hashOf(bytes);
        hashes.emplace(p, h);
        contentKey = fnv1a(p, contentKey);
        contentKey = fnv1a(h ? std::string_view("+") : std::string_view("-"), contentKey);
        if (h) {
            for (int i = 0; i < 8; ++i) contentKey = (contentKey ^ ((*h >> (8 * i)) & 0xFF)) * kFnvPrime;
        }
    }

    // Every member is updated before any user callback runs.
    if (applied) {
        theme_->assign(*result.theme);
        scaleDependent_ = usedScale || result.scaleDependent;
        parsedScale_ = scale;
        retire(std::exchange(textures_, std::move(created)));
        lastGood_.clear();
        for (const auto& entry : hashes) lastGood_.push_back(entry.first);
    }
    watched_ = std::move(hashes);
    ok_ = applied;
    diagnostics_ = std::move(result.diagnostics);
    const bool report = !diagnostics_.empty() && lastKey_ != contentKey;
    lastKey_ = contentKey;

    const std::shared_ptr<bool> alive = alive_;
    if (report && options_.onDiagnostics) {
        // A copy: the callback may destroy this ThemeFile.
        const std::vector<ThemeDiagnostic> diagnostics = diagnostics_;
        options_.onDiagnostics(diagnostics);
        if (!*alive) return applied;
    }
    // Last: a slot may destroy this ThemeFile.
    if (applied && !initial) reloaded.emit();
    return applied;
}

void ThemeFile::retire(std::vector<ImageAsset> old) {
    if (old.empty()) return;
    for (ImageAsset& a : old) retired_.push_back(std::move(a));
    // Widgets still hold the replaced skins until the next update() re-resolves them. A timer
    // added now fires in the next update(), before its style step but after anything painted
    // in between; a timer added by the poll timer fires in the update after this one.
    if (retireTimer_ == TimerId::Invalid) {
        retireTimer_ = ctx_.addTimer(0, [this] {
            retireTimer_ = TimerId::Invalid;
            retired_.clear();
        });
    }
}

}  // namespace wb
