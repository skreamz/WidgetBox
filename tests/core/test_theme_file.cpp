#include <doctest/doctest.h>

#include <cstddef>
#include <expected>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <sys/types.h>
#endif

#include "scratch.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// In-memory files, shared with the reader so a test can edit them after the ThemeFile read
// them. afterRead (when set) runs once, right after the next read returns its bytes.
struct Files {
    std::shared_ptr<std::map<std::string, std::string>> map = std::make_shared<std::map<std::string, std::string>>();
    std::shared_ptr<std::function<void()>> afterRead = std::make_shared<std::function<void()>>();
    std::shared_ptr<int> reads = std::make_shared<int>(0);

    std::string& operator[](const std::string& path) { return (*map)[path]; }
    void erase(const std::string& path) { map->erase(path); }
    wb::FileReader reader() const {
        return [files = map, after = afterRead,
                count = reads](const std::string& path) -> std::optional<std::string> {
            ++*count;
            std::optional<std::string> out;
            if (auto it = files->find(path); it != files->end()) out = it->second;
            if (*after) std::exchange(*after, {})();
            return out;
        };
    }
};

wb::ThemeFileOptions optionsFor(const Files& f) { return {.read = f.reader()}; }

std::string svg(const char* fill, int size = 4) {
    const std::string s = std::to_string(size);
    return "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + s + "\" height=\"" + s + "\"><rect width=\"" + s +
           "\" height=\"" + s + "\" fill=\"" + fill + "\"/></svg>";
}

const std::string kRadius4 = "@base dark;\nButton { radius: 4; }";
const std::string kRadius9 = "@base dark;\nButton { radius: 9; }";

float buttonRadius(const wb::ThemeFile& f) { return f.theme()->resolve("Button", "", {}).radius; }

// Every texture the last rendered frame draws (other than Invalid) still exists in the renderer.
bool drawnTexturesLive(const wb::test::RecordingRenderer& rr) {
    if (rr.renderCalls.empty()) return false;
    for (const auto& frame : rr.renderCalls.back())
        for (const auto& cmd : frame.drawList.commands)
            if (cmd.texture != wb::TextureId::Invalid && !rr.textures.contains(cmd.texture)) return false;
    return true;
}

bool drawsTexture(const wb::test::RecordingRenderer& rr, wb::TextureId id) {
    if (rr.renderCalls.empty()) return false;
    for (const auto& frame : rr.renderCalls.back())
        for (const auto& cmd : frame.drawList.commands)
            if (cmd.texture == id) return true;
    return false;
}

}  // namespace

TEST_CASE("a ThemeFile parses at once and its theme drives widgets through setTheme") {
    wb::Context ctx;
    auto& w = ctx.createWindow({});
    Files files;
    files["theme.wbtheme"] = kRadius4;
    wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
    CHECK(f.ok());
    CHECK(f.diagnostics().empty());
    CHECK(f.path() == "theme.wbtheme");
    ctx.setTheme(f.theme());
    auto& b = w.root().add<wb::Button>("x");
    ctx.update(0);
    CHECK(b.style().radius == 4);
    CHECK(&ctx.theme() == f.theme().get());
}

TEST_CASE("a hot reload that changes a density token re-measures a Button") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{400, 400}});
    Files files;
    files["theme.wbtheme"] = "@base dark;\n@tokens { control-pad-y: 6; }";
    wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
    REQUIRE(f.ok());
    ctx.setTheme(f.theme());
    auto& col = w.root().add<wb::Column>();
    auto& b = col.add<wb::Button>("x");
    ctx.update(0);
    const float before = b.bounds().h;
    REQUIRE(b.style().padding.top == 6);
    files["theme.wbtheme"] = "@base dark;\n@tokens { control-pad-y: 1; }";
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    REQUIRE(f.ok());
    ctx.update(0);
    CHECK(b.style().padding.top == 1);
    // Through layout: the Column measures the Button through measureCached.
    CHECK(b.bounds().h == doctest::Approx(before - 10));
    CHECK(b.measureCached({}).h == doctest::Approx(before - 10));
}

TEST_CASE("a change is applied only after it is stable for one poll") {
    wb::Context ctx;
    auto& w = ctx.createWindow({});
    Files files;
    files["theme.wbtheme"] = kRadius4;
    wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
    int reloads = 0;
    f.reloaded.connect([&] { ++reloads; });
    ctx.setTheme(f.theme());
    auto& b = w.root().add<wb::Button>("x");
    ctx.update(0);
    CHECK_FALSE(f.poll());  // unchanged

    files["theme.wbtheme"] = kRadius9;
    CHECK_FALSE(f.poll());
    ctx.update(0);
    CHECK(b.style().radius == 4);
    CHECK(f.poll());
    ctx.update(0);
    CHECK(b.style().radius == 9);
    CHECK(reloads == 1);
    CHECK_FALSE(f.poll());

    // Truncated (a non-atomic save in progress), then complete before the next poll.
    files["theme.wbtheme"] = "@base dark;\nButton { rad";
    CHECK_FALSE(f.poll());
    files["theme.wbtheme"] = "@base dark;\nButton { radius: 7; }";
    CHECK_FALSE(f.poll());
    ctx.update(0);
    CHECK(b.style().radius == 9);
    CHECK(f.ok());
    CHECK(f.poll());
    ctx.update(0);
    CHECK(b.style().radius == 7);
    CHECK(f.ok());
    CHECK(reloads == 2);
}

TEST_CASE("a poll parses exactly the bytes it hashed") {
    wb::Context ctx;
    Files files;
    files["theme.wbtheme"] = kRadius4;
    wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
    files["theme.wbtheme"] = kRadius9;
    CHECK_FALSE(f.poll());
    // The editor truncates the file right after the second poll hashed it: a parse that read
    // the file again would see the half-saved text.
    *files.afterRead = [&] { files["theme.wbtheme"] = "@base dark;\nButton { rad"; };
    CHECK(f.poll());
    CHECK(f.ok());
    CHECK(buttonRadius(f) == 9);
    // The truncated text is a new change, applied (and failing) only once stable.
    CHECK_FALSE(f.poll());
    CHECK_FALSE(f.poll());
    CHECK_FALSE(f.ok());
    CHECK(buttonRadius(f) == 9);
}

TEST_CASE("the first parse records the bytes it parsed, not a later read") {
    wb::Context ctx;
    Files files;
    files["theme.wbtheme"] = kRadius4;
    // Saved again right after the constructor read it.
    *files.afterRead = [&] { files["theme.wbtheme"] = kRadius9; };
    wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
    CHECK(buttonRadius(f) == 4);
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(buttonRadius(f) == 9);
}

TEST_CASE("the poll timer drives reload") {
    wb::Context ctx;
    auto& w = ctx.createWindow({});
    Files files;
    files["theme.wbtheme"] = kRadius4;
    wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
    ctx.setTheme(f.theme());
    auto& b = w.root().add<wb::Button>("x");
    ctx.update(0);
    REQUIRE(ctx.timeUntilNextTimer());
    CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(0.25));
    files["theme.wbtheme"] = kRadius9;
    ctx.update(0.25);
    CHECK(b.style().radius == 4);
    ctx.update(0.25);
    CHECK(b.style().radius == 9);
    REQUIRE(ctx.timeUntilNextTimer());  // re-armed
    CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(0.25));
}

TEST_CASE("a broken edit keeps the previous theme and reports once") {
    wb::Context ctx;
    auto& w = ctx.createWindow({});
    Files files;
    files["theme.wbtheme"] = kRadius4;
    int reports = 0;
    std::string first;
    auto opts = optionsFor(files);
    opts.onDiagnostics = [&](std::span<const wb::ThemeDiagnostic> d) {
        ++reports;
        if (!d.empty()) first = d[0].format();
    };
    wb::ThemeFile f(ctx, "theme.wbtheme", opts);
    CHECK(reports == 0);
    ctx.setTheme(f.theme());
    auto& b = w.root().add<wb::Button>("x");
    ctx.update(0);

    files["theme.wbtheme"] = "@base dark;\nButton { radius: ; }";
    for (int i = 0; i < 5; ++i) CHECK_FALSE(f.poll());
    CHECK(reports == 1);
    CHECK_FALSE(f.ok());
    REQUIRE_FALSE(f.diagnostics().empty());
    CHECK(f.diagnostics()[0].format().starts_with("theme.wbtheme:2:"));
    CHECK(first.starts_with("theme.wbtheme:2:"));
    ctx.update(0);
    CHECK(b.style().radius == 4);

    files["theme.wbtheme"] = kRadius9;
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(f.ok());
    CHECK(f.diagnostics().empty());
    ctx.update(0);
    CHECK(b.style().radius == 9);
    CHECK(reports == 1);
}

TEST_CASE("a root file deleted mid-run keeps the theme and recovers when it returns") {
    wb::Context ctx;
    Files files;
    files["theme.wbtheme"] = kRadius9;
    int reports = 0;
    auto opts = optionsFor(files);
    opts.onDiagnostics = [&](std::span<const wb::ThemeDiagnostic>) { ++reports; };
    wb::ThemeFile f(ctx, "theme.wbtheme", opts);
    REQUIRE(f.ok());

    files.erase("theme.wbtheme");
    for (int i = 0; i < 5; ++i) CHECK_FALSE(f.poll());
    CHECK_FALSE(f.ok());
    CHECK(reports == 1);
    REQUIRE(f.diagnostics().size() == 1);
    CHECK(f.diagnostics()[0].format() == "theme.wbtheme: error: cannot read 'theme.wbtheme'");
    CHECK(buttonRadius(f) == 9);

    files["theme.wbtheme"] = kRadius4;
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(f.ok());
    CHECK(buttonRadius(f) == 4);
    CHECK(reports == 1);
}

TEST_CASE("an edited import reloads the theme") {
    wb::Context ctx;
    Files files;
    files["t/theme.wbtheme"] = "@base dark;\n@import \"parts/button.wbtheme\";";
    files["t/parts/button.wbtheme"] = "Button { radius: 5; }";
    wb::ThemeFile f(ctx, "t/theme.wbtheme", optionsFor(files));
    REQUIRE(f.ok());
    CHECK(buttonRadius(f) == 5);
    files["t/parts/button.wbtheme"] = "Button { radius: 6; }";
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(buttonRadius(f) == 6);
}

TEST_CASE("after a failed parse both its files and the last good files are watched") {
    wb::Context ctx;
    Files files;
    files["theme.wbtheme"] = "@base dark;\n@import \"a.wbtheme\";";
    files["a.wbtheme"] = "Button { radius: 5; }";
    int reports = 0;
    auto opts = optionsFor(files);
    opts.onDiagnostics = [&](std::span<const wb::ThemeDiagnostic>) { ++reports; };
    wb::ThemeFile f(ctx, "theme.wbtheme", opts);
    REQUIRE(f.ok());

    // The new import does not exist yet: the parse fails, and creating it is seen.
    files["theme.wbtheme"] = "@base dark;\n@import \"b.wbtheme\";";
    CHECK_FALSE(f.poll());
    CHECK_FALSE(f.poll());
    CHECK_FALSE(f.ok());
    CHECK(reports == 1);
    files["b.wbtheme"] = "Button { radius: 6; }";
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(f.ok());
    CHECK(buttonRadius(f) == 6);

    // Failing again (c is missing): the last good file b is still watched.
    files["theme.wbtheme"] = "@base dark;\n@import \"c.wbtheme\";";
    CHECK_FALSE(f.poll());
    CHECK_FALSE(f.poll());
    CHECK(reports == 2);
    files["b.wbtheme"] = "Button { radius: 7; }";
    CHECK_FALSE(f.poll());
    CHECK_FALSE(f.poll());  // re-parsed (still failing): reported for the new content
    CHECK(reports == 3);
    // Going back to b applies its edited content.
    files["theme.wbtheme"] = "@base dark;\n@import \"b.wbtheme\";";
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(buttonRadius(f) == 7);
}

TEST_CASE("the theme object identity never changes across reloads") {
    wb::Context ctx;
    Files files;
    files["theme.wbtheme"] = kRadius4;
    wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
    const wb::Theme* id = f.theme().get();
    files["theme.wbtheme"] = kRadius9;
    CHECK(f.reload());
    CHECK(f.theme().get() == id);
    files["theme.wbtheme"] = "Button {";
    CHECK_FALSE(f.reload());
    CHECK(f.theme().get() == id);
    CHECK(buttonRadius(f) == 9);
}

TEST_CASE("a first parse failure leaves the dark theme in place") {
    wb::Context ctx;
    Files files;
    files["theme.wbtheme"] = "@base light;\nButton { radius: ; }";
    wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
    CHECK_FALSE(f.ok());
    CHECK(f.theme()->resolve("Button", "", {}) == wb::themes::dark()->resolve("Button", "", {}));
    CHECK_FALSE(f.theme()->tokens().isLight);

    // A missing file too; it is applied once it appears.
    wb::ThemeFile g(ctx, "gone.wbtheme", optionsFor(files));
    CHECK_FALSE(g.ok());
    REQUIRE(g.diagnostics().size() == 1);
    CHECK(g.diagnostics()[0].format() == "gone.wbtheme: error: cannot read 'gone.wbtheme'");
    CHECK(g.theme()->resolve("Button", "", {}) == wb::themes::dark()->resolve("Button", "", {}));
    files["gone.wbtheme"] = kRadius9;
    CHECK_FALSE(g.poll());
    CHECK(g.poll());
    CHECK(g.ok());
    CHECK(buttonRadius(g) == 9);
}

TEST_CASE("a skin image is uploaded, replaced on reload and destroyed with the ThemeFile") {
    wb::Context ctx;
    wb::test::RecordingRenderer rr;
    ctx.setRenderer(&rr);
    const std::size_t baseTextures = wb::test::registeredTextures(ctx);
    const int baseCreates = rr.createCalls, baseDestroys = rr.destroyCalls;
    Files files;
    files["t/skin.svg"] = svg("#ff0000");
    files["t/theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.svg\"), 1); }";
    wb::TextureId second{};
    {
        wb::ThemeFile f(ctx, "t/theme.wbtheme", optionsFor(files));
        REQUIRE(f.ok());
        CHECK(rr.createCalls == baseCreates + 1);
        const auto skin = f.theme()->resolve("Button", "", {}).skin;
        REQUIRE(skin);
        const wb::TextureId first = skin->texture;
        CHECK(rr.textures.contains(first));
        CHECK(skin->textureSize == wb::Size{4, 4});

        files["t/skin.svg"] = svg("#0000ff", 6);
        CHECK_FALSE(f.poll());
        CHECK(f.poll());
        CHECK(rr.createCalls == baseCreates + 2);
        const auto skin2 = f.theme()->resolve("Button", "", {}).skin;
        REQUIRE(skin2);
        second = skin2->texture;
        CHECK(second != first);
        CHECK(skin2->textureSize == wb::Size{6, 6});
        // The old texture outlives the assign until the next update re-resolves every widget.
        CHECK(rr.destroyCalls == baseDestroys);
        ctx.update(0);
        CHECK(rr.destroyCalls == baseDestroys + 1);
        CHECK_FALSE(rr.textures.contains(first));
        CHECK(rr.textures.contains(second));
        CHECK(wb::test::registeredTextures(ctx) == baseTextures + 1);
    }
    CHECK(rr.destroyCalls == baseDestroys + 2);
    CHECK_FALSE(rr.textures.contains(second));
    CHECK(wb::test::registeredTextures(ctx) == baseTextures);
    CHECK_FALSE(ctx.timeUntilNextTimer());
    ctx.setRenderer(nullptr);
}

TEST_CASE("a reload between frames never leaves a frame drawing a destroyed texture") {
    wb::Context ctx;
    wb::test::RecordingRenderer rr;
    ctx.setRenderer(&rr);
    auto& w = ctx.createWindow({.size = {200, 100}});
    Files files;
    files["skin.svg"] = svg("#ff0000");
    files["theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.svg\"), 1); }";
    {
        wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
        ctx.setTheme(f.theme());
        w.root().add<wb::Button>("x");
        ctx.update(0);
        ctx.render();
        const wb::TextureId first = f.theme()->resolve("Button", "", {}).skin->texture;
        CHECK(drawsTexture(rr, first));

        // Reloaded outside update(), then a frame before any update: the widget still holds the
        // old skin, which must still exist.
        files["skin.svg"] = svg("#00ff00");
        CHECK_FALSE(f.poll());
        CHECK(f.poll());
        ctx.requestRedraw();
        ctx.render();
        CHECK(drawsTexture(rr, first));
        CHECK(drawnTexturesLive(rr));

        // The next update re-resolves and only then drops the old texture.
        ctx.update(0);
        ctx.render();
        const wb::TextureId second = f.theme()->resolve("Button", "", {}).skin->texture;
        CHECK(drawsTexture(rr, second));
        CHECK_FALSE(rr.textures.contains(first));
        CHECK(drawnTexturesLive(rr));

        // A prepared frame (borrowing hosts) survives a reload made before it is rendered.
        ctx.requestRedraw();
        ctx.prepareFrame();
        files["skin.svg"] = svg("#0000ff");
        CHECK_FALSE(f.poll());
        CHECK(f.poll());
        ctx.render();
        CHECK(drawsTexture(rr, second));
        CHECK(drawnTexturesLive(rr));
        ctx.update(0);
    }
    ctx.setTheme(nullptr);
    ctx.setRenderer(nullptr);
}

TEST_CASE("a missing image keeps the previous theme") {
    wb::Context ctx;
    wb::test::RecordingRenderer rr;
    ctx.setRenderer(&rr);
    Files files;
    files["skin.svg"] = svg("#ff0000");
    files["theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.svg\"), 1); }";
    wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
    const wb::TextureId first = f.theme()->resolve("Button", "", {}).skin->texture;
    const std::size_t textures = wb::test::registeredTextures(ctx);

    // One image loads, the other is missing: the parse fails and the loaded one is destroyed.
    files["other.svg"] = svg("#00ff00");
    files["theme.wbtheme"] =
        "@base dark;\nButton { skin: nine-slice(image(\"other.svg\"), 1); }\n"
        "Label { skin: nine-slice(image(\"gone.svg\"), 1); }";
    CHECK_FALSE(f.poll());
    CHECK_FALSE(f.poll());
    CHECK_FALSE(f.ok());
    REQUIRE_FALSE(f.diagnostics().empty());
    CHECK(f.diagnostics()[0].message.find("gone.svg") != std::string::npos);
    CHECK(f.theme()->resolve("Button", "", {}).skin->texture == first);
    CHECK(wb::test::registeredTextures(ctx) == textures);
    CHECK(rr.textures.contains(first));

    // The missing image is watched: creating it applies the theme.
    files["gone.svg"] = svg("#0000ff");
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(f.ok());
    ctx.update(0);
    CHECK(wb::test::registeredTextures(ctx) == textures + 1);
    CHECK_FALSE(rr.textures.contains(first));
}

TEST_CASE("a host image loader is used, and its paths are still watched through read") {
    wb::Context ctx;
    Files files;
    files["skin.png"] = "v1";
    files["theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.png\"), 1); }";
    std::vector<std::string> loaded;
    auto opts = optionsFor(files);
    opts.imageLoader = [&](const wb::ImageRequest& req) -> std::expected<wb::LoadedImage, std::string> {
        loaded.push_back(req.path);
        wb::LoadedImage out;
        out.image.width = out.image.height = 2;
        out.image.rgba.assign(16, std::byte{255});
        return out;
    };
    wb::ThemeFile f(ctx, "theme.wbtheme", opts);
    REQUIRE(f.ok());
    CHECK(loaded == std::vector<std::string>{"skin.png"});
    CHECK(f.theme()->resolve("Button", "", {}).skin->textureSize == wb::Size{2, 2});
    files["skin.png"] = "v2";
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(loaded.size() == 2);
}

TEST_CASE("a font is loaded once and a changed font file only warns") {
    wb::Context ctx;
    Files files;
    files["t/fonts/a.ttf"] = "FONT-1";
    files["t/theme.wbtheme"] = "@base dark;\n@font \"Brand\" \"fonts/a.ttf\";\nButton { radius: 4; }";
    struct Call {
        std::string family, path, bytes;
    };
    std::vector<Call> calls;
    auto opts = optionsFor(files);
    opts.loadFont = [&](const wb::ThemeFontRef& ref, std::span<const std::byte> bytes) -> std::optional<std::string> {
        calls.push_back({ref.family, ref.path, std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size())});
        return std::nullopt;
    };
    wb::ThemeFile f(ctx, "t/theme.wbtheme", opts);
    REQUIRE(f.ok());
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].family == "Brand");
    CHECK(calls[0].path == "t/fonts/a.ttf");
    CHECK(calls[0].bytes == "FONT-1");
    CHECK(f.diagnostics().empty());

    files["t/theme.wbtheme"] = "@base dark;\n@font \"Brand\" \"fonts/a.ttf\";\nButton { radius: 9; }";
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(calls.size() == 1);

    files["t/fonts/a.ttf"] = "FONT-2";
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(calls.size() == 1);
    CHECK(f.ok());
    REQUIRE(f.diagnostics().size() == 1);
    CHECK(f.diagnostics()[0].severity == wb::ThemeDiagnostic::Severity::Warning);
    // Located at the @font's path in the theme file, so a log scan for ".wbtheme" sees it.
    CHECK(f.diagnostics()[0].format() == "t/theme.wbtheme:2:15: warning: font file 't/fonts/a.ttf' changed: font "
                                         "files are not reloaded; restart to apply");

    // A registered font file that can no longer be read says so.
    files.erase("t/fonts/a.ttf");
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(f.ok());
    REQUIRE(f.diagnostics().size() == 1);
    CHECK(f.diagnostics()[0].format() == "t/theme.wbtheme:2:15: warning: cannot read font file 't/fonts/a.ttf'");
    CHECK(calls.size() == 1);

    // Without a loader every @font warns.
    files["u.wbtheme"] = "@font \"Brand\" \"x.ttf\";";
    wb::ThemeFile g(ctx, "u.wbtheme", optionsFor(files));
    CHECK(g.ok());
    REQUIRE(g.diagnostics().size() == 1);
    CHECK(g.diagnostics()[0].format() == "u.wbtheme:1:15: warning: fonts need a loader: 'x.ttf' is not loaded");
}

TEST_CASE("watch false starts no timer and destroying the ThemeFile cancels its timer") {
    wb::Context ctx;
    Files files;
    files["theme.wbtheme"] = kRadius4;
    {
        auto opts = optionsFor(files);
        opts.watch = false;
        wb::ThemeFile f(ctx, "theme.wbtheme", opts);
        CHECK_FALSE(ctx.timeUntilNextTimer());
    }
    {
        wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
        CHECK(ctx.timeUntilNextTimer());
    }
    CHECK_FALSE(ctx.timeUntilNextTimer());
    ctx.update(1.0);  // a dangling timer would run on the destroyed ThemeFile
}

TEST_CASE("an invalid poll interval counts as 0.25 s") {
    wb::Context ctx;
    Files files;
    files["theme.wbtheme"] = kRadius4;
    for (double s : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        auto opts = optionsFor(files);
        opts.pollSeconds = s;
        wb::ThemeFile f(ctx, "theme.wbtheme", opts);
        REQUIRE(ctx.timeUntilNextTimer());
        CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(0.25));
    }
}

TEST_CASE("a ThemeFile destroyed by its own reloaded slot inside the poll timer is safe") {
    wb::Context ctx;
    wb::test::RecordingRenderer rr;
    ctx.setRenderer(&rr);
    const std::size_t baseTextures = wb::test::registeredTextures(ctx);
    Files files;
    files["skin.svg"] = svg("#ff0000");
    files["theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.svg\"), 1); }";
    auto f = std::make_unique<wb::ThemeFile>(ctx, "theme.wbtheme", optionsFor(files));
    bool after = false;
    f->reloaded.connect([&] { f.reset(); });
    f->reloaded.connect([&] { after = true; });  // never runs: the signal died mid-emit
    files["skin.svg"] = svg("#00ff00");
    ctx.update(0.25);
    ctx.update(0.25);
    CHECK_FALSE(f);
    CHECK_FALSE(after);
    CHECK_FALSE(ctx.timeUntilNextTimer());
    CHECK(wb::test::registeredTextures(ctx) == baseTextures);
    ctx.update(1.0);
    ctx.setRenderer(nullptr);
}

TEST_CASE("a ThemeFile destroyed by its onDiagnostics callback inside the poll timer is safe") {
    wb::Context ctx;
    Files files;
    files["theme.wbtheme"] = kRadius4;
    std::unique_ptr<wb::ThemeFile> f;
    int reloads = 0;
    auto opts = optionsFor(files);
    opts.onDiagnostics = [&](std::span<const wb::ThemeDiagnostic>) { f.reset(); };
    f = std::make_unique<wb::ThemeFile>(ctx, "theme.wbtheme", opts);
    f->reloaded.connect([&] { ++reloads; });
    // A successful parse with a Warning reports, then would emit reloaded.
    files["theme.wbtheme"] = "@base dark;\nButton { radius: 9; bogus: 1; }";
    ctx.update(0.25);
    ctx.update(0.25);
    CHECK_FALSE(f);
    CHECK(reloads == 0);
    CHECK_FALSE(ctx.timeUntilNextTimer());
    ctx.update(1.0);
}

TEST_CASE("destroying a ThemeFile with replaced textures still pending destroys them all") {
    wb::Context ctx;
    wb::test::RecordingRenderer rr;
    ctx.setRenderer(&rr);
    const std::size_t baseTextures = wb::test::registeredTextures(ctx);
    Files files;
    files["skin.svg"] = svg("#ff0000");
    files["theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.svg\"), 1); }";
    {
        wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
        files["skin.svg"] = svg("#00ff00");
        CHECK(f.reload());
        files["skin.svg"] = svg("#0000ff");
        CHECK(f.reload());
        CHECK(wb::test::registeredTextures(ctx) == baseTextures + 3);
    }
    CHECK(wb::test::registeredTextures(ctx) == baseTextures);
    CHECK(rr.textures.size() == baseTextures);
    CHECK_FALSE(ctx.timeUntilNextTimer());
    ctx.update(0);
    ctx.setRenderer(nullptr);
}

TEST_CASE("readFileBytes reads binary files and reports a missing one") {
    const auto png = wb::readFileBytes(WB_TEST_ASSETS_DIR "/quadrants.png");
    REQUIRE(png);
    REQUIRE(png->size() > 8);
    CHECK(png->substr(1, 3) == "PNG");
    CHECK(png->find('\r') != std::string::npos);  // the PNG signature: no newline translation
    CHECK_FALSE(wb::readFileBytes(WB_TEST_ASSETS_DIR "/no-such-file.png"));
    CHECK_FALSE(wb::readFileBytes(WB_TEST_ASSETS_DIR));  // a directory, not an empty file
    CHECK_FALSE(wb::readFileBytes(WB_TEST_TMP_DIR));

    // Larger than one 64 KiB chunk.
    const std::string big = wb::test::scratchPath("big.bin");
    std::string content(200 * 1024 + 7, '\0');
    for (std::size_t i = 0; i < content.size(); ++i) content[i] = static_cast<char>(i * 31);
    { std::ofstream(big, std::ios::binary | std::ios::trunc) << content; }
    const auto bigRead = wb::readFileBytes(big);
    REQUIRE(bigRead);
    CHECK(*bigRead == content);

    // An empty file is empty, not missing.
    const std::string empty = wb::test::scratchPath("empty.bin");
    { std::ofstream(empty, std::ios::binary | std::ios::trunc); }
    const auto emptyRead = wb::readFileBytes(empty);
    REQUIRE(emptyRead);
    CHECK(emptyRead->empty());
#ifdef __linux__
    // Size-less files (their end offset says nothing) read to their real end.
    const auto status = wb::readFileBytes("/proc/self/status");
    REQUIRE(status);
    CHECK(status->find("Name:") == 0);
#endif
}

namespace {

void writeBytes(const std::string& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out);
    out << bytes;
}

bool hasMessage(const wb::ThemeFile& f, const std::string& message) {
    for (const auto& d : f.diagnostics())
        if (d.message == message) return true;
    return false;
}

}  // namespace

TEST_CASE("readFileBytes refuses a file larger than its cap") {
    const std::string path = wb::test::scratchPath("cap.bin");
    writeBytes(path, std::string(150 * 1024, 'x'));
    CHECK(wb::readFileBytes(path, 150 * 1024));
    CHECK_FALSE(wb::readFileBytes(path, 150 * 1024 - 1));
    CHECK_FALSE(wb::readFileBytes(path, 10));
    CHECK(wb::kDefaultMaxFileBytes == std::size_t{64} << 20);
}

#ifndef _WIN32
TEST_CASE("readFileBytes refuses a FIFO without blocking") {
    const std::string fifo = wb::test::scratchPath("theme.fifo");
    REQUIRE(mkfifo(fifo.c_str(), 0600) == 0);
    // Opening a FIFO with no writer would block forever.
    CHECK_FALSE(wb::readFileBytes(fifo));
}
#endif

#ifdef __linux__
TEST_CASE("readFileBytes refuses a device such as dev/zero") {
    // Endless: read to its end it grows until bad_alloc.
    CHECK_FALSE(wb::readFileBytes("/dev/zero"));
    CHECK_FALSE(wb::readFileBytes("/dev/null"));
}
#endif

#ifndef _WIN32
TEST_CASE("a theme whose imports, images and fonts name a FIFO or a device cannot read them") {
    wb::Context ctx;
    const std::string fifo = wb::test::scratchPath("import.fifo");
    REQUIRE(mkfifo(fifo.c_str(), 0600) == 0);
#ifdef __linux__
    const std::string device = "/dev/zero";
#else
    const std::string device = fifo;
#endif
    const std::string theme = wb::test::scratchPath("special.wbtheme");
    writeBytes(theme, "@base dark;\n@import \"" + fifo + "\";\n@import \"" + device +
                          "\";\nButton { skin: nine-slice(image(\"" + device + "\"), 1); }\n");
    wb::ThemeFile f(ctx, theme);  // the default reader
    CHECK_FALSE(f.ok());
    CHECK(hasMessage(f, "cannot read '" + fifo + "'"));
    CHECK(hasMessage(f, "cannot read '" + device + "'"));
    CHECK(hasMessage(f, "cannot load image '" + device + "'"));
    // A poll re-reads them all: still no block and no throw.
    CHECK_FALSE(f.poll());
    CHECK_FALSE(f.reload());

    const std::string fontTheme = wb::test::scratchPath("special-font.wbtheme");
    writeBytes(fontTheme, "@font \"Brand\" \"" + device + "\";\n");
    int fontCalls = 0;
    wb::ThemeFile g(ctx, fontTheme, {.loadFont = [&](const wb::ThemeFontRef&, std::span<const std::byte>) -> std::optional<std::string> {
                        ++fontCalls;
                        return std::nullopt;
                    }});
    CHECK(g.ok());
    CHECK(fontCalls == 0);
    REQUIRE(g.diagnostics().size() == 1);
    CHECK(g.diagnostics()[0].message.starts_with("cannot read font file '" + device + "'"));
}
#endif

TEST_CASE("ThemeFileOptions::maxFileBytes makes a larger file unreadable, whatever the reader") {
    wb::Context ctx;
    Files files;
    files["theme.wbtheme"] = "@base dark;\n@import \"big.wbtheme\";";
    files["big.wbtheme"] = "Button { radius: 4; }" + std::string(100, ' ');
    auto opts = optionsFor(files);
    opts.maxFileBytes = 100;
    wb::ThemeFile f(ctx, "theme.wbtheme", opts);
    CHECK_FALSE(f.ok());
    CHECK(hasMessage(f, "cannot read 'big.wbtheme'"));
    // Fits again: applied by the next stable polls.
    files["big.wbtheme"] = "Button { radius: 4; }";
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(f.ok());
    CHECK(buttonRadius(f) == 4);

    // The default reader gets the cap too.
    const std::string root = wb::test::scratchPath("capped.wbtheme");
    writeBytes(root, "@base dark;\nButton { radius: 5; }\n" + std::string(200, ' '));
    wb::ThemeFile g(ctx, root, {.maxFileBytes = 100});
    CHECK_FALSE(g.ok());
    CHECK(hasMessage(g, "cannot read '" + root + "'"));
    wb::ThemeFile h(ctx, root);
    CHECK(h.ok());
}

TEST_CASE("ThemeFileOptions::root confines imports, images and fonts") {
    wb::Context ctx;
    Files files;
    files["t/theme.wbtheme"] = "@base dark;\n@import \"../secret.txt\";\nButton { radius: 4; }";
    files["secret.txt"] = "Button { radius: 9; }";
    auto opts = optionsFor(files);
    opts.root = "t";
    wb::ThemeFile f(ctx, "t/theme.wbtheme", opts);
    CHECK_FALSE(f.ok());
    REQUIRE(f.diagnostics().size() == 1);
    CHECK(f.diagnostics()[0].format() == "t/theme.wbtheme:2:9: error: 'secret.txt' is outside the theme root 't'");
    CHECK(*files.reads == 1);  // only the theme file itself

    opts.root.reset();
    wb::ThemeFile g(ctx, "t/theme.wbtheme", opts);
    CHECK(g.ok());
    CHECK(*files.reads == 3);  // the theme file and secret.txt
}

namespace {

// A reader over `files` that throws std::runtime_error("disk on fire") for the path in *throwFor.
wb::FileReader throwingReader(const Files& files, std::shared_ptr<std::string> throwFor) {
    return [inner = files.reader(), throwFor](const std::string& path) -> std::optional<std::string> {
        if (*throwFor == path) throw std::runtime_error("disk on fire");
        return inner(path);
    };
}

bool hasMessagePart(const wb::ThemeFile& f, const std::string& part) {
    for (const auto& d : f.diagnostics())
        if (d.message.find(part) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST_CASE("a read that throws is an Error, also inside the poll timer, and is not retried in a loop") {
    wb::Context ctx;
    Files files;
    files["theme.wbtheme"] = "@base dark;\n@import \"a.wbtheme\";\nButton { radius: 4; }";
    files["a.wbtheme"] = "";
    auto throwFor = std::make_shared<std::string>();
    int reports = 0;
    auto opts = optionsFor(files);
    opts.read = throwingReader(files, throwFor);
    opts.onDiagnostics = [&](std::span<const wb::ThemeDiagnostic>) { ++reports; };
    wb::ThemeFile f(ctx, "theme.wbtheme", opts);
    REQUIRE(f.ok());

    *throwFor = "a.wbtheme";
    // The timer polls: the throw never escapes update().
    for (int i = 0; i < 6; ++i) CHECK_NOTHROW(ctx.update(0.25));
    CHECK_FALSE(f.ok());
    CHECK(hasMessage(f, "cannot read 'a.wbtheme'"));
    CHECK(reports == 1);
    CHECK(buttonRadius(f) == 4);

    // A direct reload reports the exception's message.
    CHECK_NOTHROW(f.reload());
    CHECK_FALSE(f.ok());
    CHECK(hasMessagePart(f, "reading 'a.wbtheme' threw: disk on fire"));

    // Recovers once the reader works again.
    throwFor->clear();
    files["theme.wbtheme"] = "@base dark;\n@import \"a.wbtheme\";\nButton { radius: 6; }";
    for (int i = 0; i < 3; ++i) ctx.update(0.25);
    CHECK(f.ok());
    CHECK(buttonRadius(f) == 6);

    // The root file itself throwing, on the first parse.
    *throwFor = "theme.wbtheme";
    std::optional<wb::ThemeFile> g;
    CHECK_NOTHROW(g.emplace(ctx, "theme.wbtheme", opts));
    CHECK_FALSE(g->ok());
    CHECK(hasMessagePart(*g, "reading 'theme.wbtheme' threw: disk on fire"));
}

TEST_CASE("a loadFont that returns a message gives a Warning at the @font, nullopt gives none") {
    wb::Context ctx;
    Files files;
    files["fonts/x.ttf"] = "FONT";
    files["fonts/y.ttf"] = "FONT";
    files["theme.wbtheme"] = "@base dark;\n@font \"Brand\" \"fonts/x.ttf\";\n@font \"Other\" \"fonts/y.ttf\";";
    std::vector<wb::ThemeDiagnostic> reported;
    int calls = 0;
    auto opts = optionsFor(files);
    opts.loadFont = [&](const wb::ThemeFontRef& ref, std::span<const std::byte>) -> std::optional<std::string> {
        ++calls;
        if (ref.family == "Brand") return "the font file '" + ref.path + "' was rejected";
        return std::nullopt;
    };
    opts.onDiagnostics = [&](std::span<const wb::ThemeDiagnostic> d) { reported.assign(d.begin(), d.end()); };
    wb::ThemeFile f(ctx, "theme.wbtheme", opts);
    CHECK(f.ok());
    REQUIRE(f.diagnostics().size() == 1);
    CHECK(f.diagnostics()[0].severity == wb::ThemeDiagnostic::Severity::Warning);
    CHECK(f.diagnostics()[0].format() == "theme.wbtheme:2:15: warning: the font file 'fonts/x.ttf' was rejected");
    REQUIRE(reported.size() == 1);
    CHECK(reported[0].format() == f.diagnostics()[0].format());

    CHECK(calls == 2);
    // The loader is not called again, but a later parse still reports its Warning.
    files["theme.wbtheme"] =
        "@base dark;\n@font \"Brand\" \"fonts/x.ttf\";\n@font \"Other\" \"fonts/y.ttf\";\nButton { radius: 3; }";
    CHECK_FALSE(f.poll());
    CHECK(f.poll());
    CHECK(calls == 2);
    REQUIRE(f.diagnostics().size() == 1);
    CHECK(f.diagnostics()[0].format() == "theme.wbtheme:2:15: warning: the font file 'fonts/x.ttf' was rejected");
}

TEST_CASE("a host image loader is asked at the window scale and its images draw at the density it reports") {
    wb::Context ctx;
    wb::test::RecordingRenderer rr;
    ctx.setRenderer(&rr);
    auto& w = ctx.createWindow({.size = {200, 100}});
    Files files;
    files["skin.svg"] = svg("#ff0000");
    files["theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.svg\"), 1); }";
    std::vector<float> scales;
    auto opts = optionsFor(files);
    // Decodes through the same reader, as a host with its own packaging would.
    opts.imageLoader = [&, read = files.reader()](const wb::ImageRequest& req) -> std::expected<wb::LoadedImage, std::string> {
        scales.push_back(req.svgScale);
        const std::optional<std::string> bytes = read(req.path);
        if (!bytes) return std::unexpected("not packaged");
        std::optional<wb::DecodedImage> img = wb::decodeImage(std::as_bytes(std::span(*bytes)), req.svgScale);
        if (!img) return std::unexpected("not an image");
        return wb::LoadedImage{std::move(*img), wb::isSvgImage(std::as_bytes(std::span(*bytes))) ? req.svgScale : 1.f};
    };
    {
        wb::ThemeFile f(ctx, "theme.wbtheme", opts);
        REQUIRE(f.ok());
        CHECK(scales == std::vector<float>{1});
        auto skin = f.theme()->resolve("Button", "", {}).skin;
        REQUIRE(skin);
        CHECK(skin->density == 1);

        w.setDpiScale(2);
        ctx.update(0);
        CHECK(scales == std::vector<float>{1, 2});
        skin = f.theme()->resolve("Button", "", {}).skin;
        REQUIRE(skin);
        CHECK(skin->textureSize == wb::Size{8, 8});
        CHECK(skin->density == 2);
        CHECK(skin->slice == wb::Insets::all(2));  // still 1 layout unit
    }
    ctx.setRenderer(nullptr);
}

TEST_CASE("a host image loader's message is an Error at the image") {
    wb::Context ctx;
    Files files;
    files["theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.png\"), 1); }";
    auto opts = optionsFor(files);
    opts.imageLoader = [](const wb::ImageRequest&) -> std::expected<wb::LoadedImage, std::string> {
        return std::unexpected("not in the asset pack");
    };
    wb::ThemeFile f(ctx, "theme.wbtheme", opts);
    CHECK_FALSE(f.ok());
    CHECK(hasMessage(f, "loading image 'skin.png': not in the asset pack"));
    CHECK(hasMessage(f, "cannot load image 'skin.png'"));
}

TEST_CASE("a loadFont or image loader that throws is an Error, and the hashes are recorded") {
    wb::Context ctx;
    Files files;
    files["fonts/x.ttf"] = "FONT";
    files["theme.wbtheme"] = "@base dark;\n@font \"Brand\" \"fonts/x.ttf\";\nButton { radius: 4; }";
    int fontCalls = 0, reports = 0;
    auto opts = optionsFor(files);
    opts.loadFont = [&](const wb::ThemeFontRef&, std::span<const std::byte>) -> std::optional<std::string> {
        ++fontCalls;
        throw std::runtime_error("bad font");
    };
    opts.onDiagnostics = [&](std::span<const wb::ThemeDiagnostic>) { ++reports; };
    std::optional<wb::ThemeFile> f;
    CHECK_NOTHROW(f.emplace(ctx, "theme.wbtheme", opts));
    CHECK_FALSE(f->ok());
    REQUIRE(f->diagnostics().size() == 1);
    CHECK(f->diagnostics()[0].format() ==
          "theme.wbtheme:2:15: error: font file 'fonts/x.ttf': the font loader threw: bad font");
    CHECK(fontCalls == 1);

    // Through the poll timer: one parse per change, no loop.
    files["theme.wbtheme"] = "@base dark;\n@font \"Brand\" \"fonts/x.ttf\";\nButton { radius: 5; }";
    for (int i = 0; i < 8; ++i) CHECK_NOTHROW(ctx.update(0.25));
    CHECK(fontCalls == 2);
    CHECK(reports == 2);
    CHECK_FALSE(f->ok());

    // An image loader.
    files["skin.png"] = "PNG";
    files["img.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.png\"), 1); }";
    auto iopts = optionsFor(files);
    iopts.imageLoader = [](const wb::ImageRequest&) -> std::expected<wb::LoadedImage, std::string> {
        throw std::runtime_error("bad image");
    };
    std::optional<wb::ThemeFile> g;
    CHECK_NOTHROW(g.emplace(ctx, "img.wbtheme", iopts));
    CHECK_FALSE(g->ok());
    CHECK(hasMessagePart(*g, "loading image 'skin.png' threw: bad image"));
    CHECK(hasMessage(*g, "cannot load image 'skin.png'"));
}

TEST_CASE("a reload while suspended reaches the renderer on resume") {
    wb::Context ctx;
    wb::test::RecordingRenderer rr;
    ctx.setRenderer(&rr);
    auto& w = ctx.createWindow({.size = {200, 100}});
    Files files;
    files["skin.svg"] = svg("#ff0000");
    files["theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.svg\"), 1); }";
    {
        wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
        ctx.setTheme(f.theme());
        w.root().add<wb::Button>("x");
        ctx.update(0);
        ctx.render();
        const wb::TextureId first = f.theme()->resolve("Button", "", {}).skin->texture;
        REQUIRE(drawsTexture(rr, first));

        ctx.suspend();
        const int calls = rr.textureCalls();
        files["skin.svg"] = svg("#00ff00");
        CHECK(f.reload());
        const wb::TextureId second = f.theme()->resolve("Button", "", {}).skin->texture;
        CHECK(second != first);
        ctx.update(0);  // re-resolves and retires the old texture: registry only
        ctx.render();   // no renderer calls while suspended
        CHECK(rr.textureCalls() == calls);
        CHECK(rr.textures.contains(first));

        ctx.resume();
        CHECK(rr.textures.contains(second));
        CHECK_FALSE(rr.textures.contains(first));
        CHECK(rr.textures.size() == wb::test::registeredTextures(ctx));
        ctx.update(0);
        ctx.render();
        CHECK(drawsTexture(rr, second));
        CHECK(drawnTexturesLive(rr));
    }
    CHECK(rr.textures.size() == wb::test::registeredTextures(ctx));
    ctx.setTheme(nullptr);
    ctx.setRenderer(nullptr);
}

TEST_CASE("a reload after device loss is uploaded with every texture on resume") {
    wb::Context ctx;
    wb::test::RecordingRenderer rr;
    ctx.setRenderer(&rr);
    auto& w = ctx.createWindow({.size = {200, 100}});
    Files files;
    files["skin.svg"] = svg("#ff0000");
    files["theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.svg\"), 1); }";
    {
        wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
        ctx.setTheme(f.theme());
        w.root().add<wb::Button>("x");
        ctx.update(0);
        ctx.render();
        const wb::TextureId first = f.theme()->resolve("Button", "", {}).skin->texture;
        REQUIRE(drawsTexture(rr, first));

        ctx.deviceLost();
        rr.textures.clear();  // the lost device took every texture with it
        files["skin.svg"] = svg("#00ff00");
        CHECK_FALSE(f.poll());
        CHECK(f.poll());
        const wb::TextureId second = f.theme()->resolve("Button", "", {}).skin->texture;
        ctx.update(0);
        CHECK(rr.textures.empty());

        ctx.resume();
        CHECK(rr.textures.contains(second));
        CHECK_FALSE(rr.textures.contains(first));
        CHECK(rr.textures.size() == wb::test::registeredTextures(ctx));
        ctx.update(0);
        ctx.render();
        CHECK(drawsTexture(rr, second));
        CHECK(drawnTexturesLive(rr));
    }
    CHECK(rr.textures.size() == wb::test::registeredTextures(ctx));
    ctx.setTheme(nullptr);
    ctx.setRenderer(nullptr);
}

// ---- Layer 3d: skins in theme files.

TEST_CASE("SVG skins rasterise at the largest window scale and re-rasterise when it changes") {
    wb::Context ctx;
    wb::test::RecordingRenderer rr;
    ctx.setRenderer(&rr);
    auto& w = ctx.createWindow({.size = {200, 100}});
    Files files;
    files["skin.svg"] = svg("#ff0000");
    files["theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.svg\"), 1); }";
    files["plain.wbtheme"] = kRadius4;
    {
        wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
        wb::ThemeFile plain(ctx, "plain.wbtheme", optionsFor(files));
        REQUIRE(f.ok());
        int reloads = 0, plainReloads = 0;
        f.reloaded.connect([&] { ++reloads; });
        plain.reloaded.connect([&] { ++plainReloads; });
        auto skin = f.theme()->resolve("Button", "", {}).skin;
        REQUIRE(skin);
        const wb::TextureId first = skin->texture;
        CHECK(skin->textureSize == wb::Size{4, 4});
        CHECK(skin->density == 1);
        CHECK(skin->slice == wb::Insets::all(1));

        w.setDpiScale(2);
        ctx.update(0);
        CHECK(reloads == 1);
        CHECK(plainReloads == 0);  // no SVG and no image-set: nothing to re-rasterise
        skin = f.theme()->resolve("Button", "", {}).skin;
        REQUIRE(skin);
        CHECK(skin->texture != first);
        CHECK(skin->textureSize == wb::Size{8, 8});
        CHECK(skin->density == 2);
        CHECK(skin->slice == wb::Insets::all(2));  // still 1 layout unit
        CHECK(rr.textures.at(skin->texture).desc.width == 8);
        // The replaced texture follows the usual retire rule.
        CHECK(rr.textures.contains(first));
        ctx.update(0);
        CHECK_FALSE(rr.textures.contains(first));
        CHECK(reloads == 1);

        // The same scale again (a change that came back) parses nothing.
        w.setDpiScale(3);
        w.setDpiScale(2);
        ctx.update(0);
        CHECK(reloads == 1);
    }
    ctx.setRenderer(nullptr);
}

TEST_CASE("an SVG skin region picks the same art at every window scale") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {200, 100}});
    Files files;
    files["sheet.svg"] = svg("#ff0000", 8);
    files["theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"sheet.svg\", 4, 0, 4, 4), 1); }";
    wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
    REQUIRE(f.ok());
    // The skin's uv rect (the region over the texture size) and its corners in layout units.
    const auto uvs = [&] {
        const auto s = f.theme()->resolve("Button", "", {}).skin;
        REQUIRE(s);
        CHECK(s->slice.left / s->density == 1);
        return wb::Rect{s->region.x / s->textureSize.w, s->region.y / s->textureSize.h,
                        s->region.w / s->textureSize.w, s->region.h / s->textureSize.h};
    };
    const wb::Rect at1 = uvs();
    CHECK(at1 == wb::Rect{0.5f, 0, 0.5f, 0.5f});
    w.setDpiScale(2);
    ctx.update(0);
    CHECK(f.theme()->resolve("Button", "", {}).skin->textureSize == wb::Size{16, 16});
    CHECK(uvs() == at1);
    w.setDpiScale(1);
    ctx.update(0);
    CHECK(uvs() == at1);
}

TEST_CASE("a ThemeFile reload asks the resolver again for every texture name it uses") {
    wb::Context ctx;
    std::map<std::string, int> calls;
    ctx.setTextureResolver([&](std::string_view n) -> std::optional<wb::TextureRef> {
        ++calls[std::string(n)];
        if (n == "gone") return std::nullopt;
        return wb::TextureRef{wb::TextureId{77}, {32, 32}, {}, 1};
    });
    Files files;
    files["theme.wbtheme"] =
        "@base dark;\nButton { skin: texture(\"ui/a\"); mark: texture(\"ui/a\") }\n"
        "Checkbox::indicator { mark: texture(\"ui/b\") }\nLabel { skin: texture(\"gone\") }";
    wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
    CHECK(f.ok());
    // An unknown name is a Warning and keeps the skin.
    REQUIRE(f.diagnostics().size() == 1);
    CHECK(f.diagnostics()[0].severity == wb::ThemeDiagnostic::Severity::Warning);
    CHECK(f.diagnostics()[0].message == "unknown texture 'gone'");
    CHECK(calls == std::map<std::string, int>{{"gone", 1}, {"ui/a", 1}, {"ui/b", 1}});
    const auto skin = f.theme()->resolve("Button", "", {}).skin;
    REQUIRE(skin);
    CHECK(skin->name == ctx.textureName("ui/a"));
    CHECK(ctx.lookupTexture(skin->name));
    CHECK(f.theme()->resolve("Label", "", {}).skin);

    CHECK(f.reload());
    CHECK(calls == std::map<std::string, int>{{"gone", 2}, {"ui/a", 2}, {"ui/b", 2}});
    // Resolved during the parse: the next update asks nothing more.
    ctx.update(0);
    CHECK(calls == std::map<std::string, int>{{"gone", 2}, {"ui/a", 2}, {"ui/b", 2}});
}

TEST_CASE("a texture resolver that throws during a ThemeFile parse is an Error") {
    wb::Context ctx;
    ctx.setTextureResolver([](std::string_view) -> std::optional<wb::TextureRef> {
        throw std::runtime_error("atlas gone");
    });
    Files files;
    files["theme.wbtheme"] = "@base dark;\nButton { skin: texture(\"ui/a\") }";
    wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
    CHECK_FALSE(f.ok());
    bool found = false;
    for (const auto& d : f.diagnostics())
        found = found || (d.severity == wb::ThemeDiagnostic::Severity::Error &&
                          d.message == "texture resolver threw: atlas gone");
    CHECK(found);
}

TEST_CASE("a hot reload changes a widget's mark on the next frame") {
    wb::Context ctx;
    wb::test::RecordingRenderer rr;
    ctx.setRenderer(&rr);
    auto& w = ctx.createWindow({.size = {200, 100}});
    Files files;
    files["tick.svg"] = svg("#ff0000");
    files["theme.wbtheme"] = "@base dark;\nCheckbox::indicator { mark: image(\"tick.svg\"); }";
    {
        wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
        REQUIRE(f.ok());
        ctx.setTheme(f.theme());
        w.root().add<wb::Checkbox>("x").setChecked(true);
        ctx.update(0);
        ctx.render();
        const wb::TextureId first = f.theme()->resolve("Checkbox", "", {}, "indicator").mark->texture;
        CHECK(drawsTexture(rr, first));

        files["tick.svg"] = svg("#00ff00");
        CHECK_FALSE(f.poll());
        CHECK(f.poll());
        const wb::TextureId second = f.theme()->resolve("Checkbox", "", {}, "indicator").mark->texture;
        CHECK(second != first);
        ctx.update(0);
        ctx.render();
        CHECK(drawsTexture(rr, second));
        CHECK_FALSE(drawsTexture(rr, first));
        CHECK(drawnTexturesLive(rr));
    }
    ctx.setTheme(nullptr);
    ctx.setRenderer(nullptr);
}

TEST_CASE("a reload between prepareFrame and render draws the prepared frame and destroys nothing it uses") {
    wb::Context ctx;
    wb::test::RecordingRenderer rr;
    ctx.setRenderer(&rr);
    auto& w = ctx.createWindow({.size = {200, 100}});
    Files files;
    files["tick.svg"] = svg("#ff0000");
    files["box.svg"] = svg("#0000ff");
    files["theme.wbtheme"] =
        "@base dark;\nCheckbox::indicator { skin: image(\"box.svg\"); mark: image(\"tick.svg\"); }";
    {
        wb::ThemeFile f(ctx, "theme.wbtheme", optionsFor(files));
        REQUIRE(f.ok());
        ctx.setTheme(f.theme());
        w.root().add<wb::Checkbox>("x").setChecked(true);
        ctx.update(0);
        const wb::Style before = f.theme()->resolve("Checkbox", "", {}, "indicator");
        const int destroys = rr.destroyCalls;

        ctx.prepareFrame();
        files["tick.svg"] = svg("#00ff00");
        files["box.svg"] = svg("#00ffff");
        CHECK(f.reload());
        ctx.render();
        CHECK(drawsTexture(rr, before.mark->texture));
        CHECK(drawsTexture(rr, before.skin->texture));
        CHECK(drawnTexturesLive(rr));
        CHECK(rr.destroyCalls == destroys);

        // The next update re-resolves the widget, then the old textures go.
        ctx.update(0);
        ctx.render();
        CHECK(rr.destroyCalls == destroys + 2);
        CHECK(drawnTexturesLive(rr));
        CHECK_FALSE(drawsTexture(rr, before.mark->texture));
    }
    ctx.setTheme(nullptr);
    ctx.setRenderer(nullptr);
}
