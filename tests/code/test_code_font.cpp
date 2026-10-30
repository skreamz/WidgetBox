#include <doctest/doctest.h>

#include <memory>

#include "code_fixture.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/layout.hpp"
#if WB_CODE_HAS_FONT
#include "widgetbox/text.hpp"
#endif

// The code font (preflight P1): installCodeFont registers the embedded JetBrains Mono with a
// wb::text::FontSystem, once; CodeEditor calls it.

using wb::code::CodeEditor;
using wb::code::installCodeFont;
using wb::code::kCodeFontFamily;
using wb::code::test::CodeFixture;
using wb::code::test::HostService;

TEST_CASE("installCodeFont is false without a FontSystem") {
    wb::Context ctx;  // the default (test) font provider
    CHECK_FALSE(installCodeFont(ctx));
#if WB_CODE_HAS_FONT
    CHECK(wb::code::codeFontData().size() > 100000);
#else
    CHECK(wb::code::codeFontData().empty());
#endif
}

#if WB_CODE_HAS_FONT
TEST_CASE("CodeEditor registers the code font once") {
    CodeFixture f("int x;\n");
    wb::text::FontSystem& fs = wb::text::install(f.ctx);
    CHECK_FALSE(fs.hasFamily(kCodeFontFamily));
    const auto gen = fs.fontsGeneration();
    {
        CodeEditor ed(f.te);
        CHECK(fs.hasFamily(kCodeFontFamily));
        CHECK(fs.fontsGeneration() == gen + 1);
        f.ctx.update(0);
        CHECK(f.te.style().fontFamily == kCodeFontFamily);  // the built-in TextEdit.code rule
    }
    // Another editor (and installCodeFont itself) finds it there.
    auto& other = f.win.root().add<wb::TextEdit>();
    CodeEditor ed2(other);
    CHECK(fs.fontsGeneration() == gen + 1);
    CHECK_FALSE(installCodeFont(f.ctx));
}

TEST_CASE("a CodeEditor outside a window needs no Context") {
    // A TextEdit outside every window has no Context: no font provider, no timers. Everything
    // still works by code; the font waits for a visibleLinesChanged.
    CodeFixture f("int x;\n");
    wb::text::FontSystem& fs = wb::text::install(f.ctx);
    wb::Column loose;
    auto& te = loose.add<wb::TextEdit>();
    te.setText("if (a) {\n    b;\n}\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(te, wb::code::CodeOptions{.uri = "u", .lexer = wb::code::cppLexer()});
    CHECK_FALSE(fs.hasFamily(kCodeFontFamily));
    CHECK(te.foldRegions().size() == 1);
    ed.addService(svc);
    CHECK(svc->opens == 1);
    svc->publish({{{{0, 4}, {0, 5}}, wb::code::Severity::Error, "a", {}, {}}});
    CHECK(ed.diagnostics().size() == 1);
    te.document().replace({{0, 0}, {0, 0}}, "x\n");  // no timer to schedule the folds on
    CHECK(ed.diagnostics()[0].range.start.line == 1);
    CHECK(ed.nextDiagnostic());
    CHECK(te.caret() == wb::TextPosition{1, 4});
}
#endif
