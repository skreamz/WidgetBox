// No built-in text of widgetbox::code escapes translation: the code editor's list, cards and menu in
// a marked language. What is checked is in tests/core/marked_language.hpp; the rest of the library
// is in tests/core/test_marked_language.cpp.
#include <doctest/doctest.h>

#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "code_fixture.hpp"
#include "marked_language.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/text_edit.hpp"

namespace {

using wb::Key;
using wb::StringId;
using wb::code::CodeEditor;
using wb::code::test::HostService;
using wb::test::marked::app;

// An editor over "φ(1, 2)" in a class of its own, with a service that answers at once. The document
// is in Greek: its text is drawn in pieces, which carry no marks.
struct Code {
    wb::test::marked::Stage& s;
    wb::TextEdit& te;
    std::shared_ptr<HostService> service = std::make_shared<HostService>();
    std::unique_ptr<CodeEditor> editor;

    explicit Code(wb::test::marked::Stage& stage) : s(stage), te(stage.col.add<wb::TextEdit>()) {
        te.setText("\u03c6(1, 2)\n\u03b1\n");
        te.layout().stretch = 1;
        s.frame();
        service->synchronous = true;
        wb::code::CodeOptions o;
        o.uri = "file:///a.cpp";
        o.lexer = wb::code::cppLexer();
        editor = std::make_unique<CodeEditor>(te, o);
        editor->addService(service);
        te.focus();
        s.frame();
    }
    void caret(wb::TextPosition p) {
        te.setSelection({p, p});
        s.frame();
    }
    wb::Popup& popup(std::string_view tag) {
        for (wb::Popup* p : wb::test::marked::all<wb::Popup>(s.win.overlay()))
            if (p->tag() == tag && p->isOpen()) return *p;
        FAIL("no open popup " << std::string(tag));
        std::abort();
    }
};

}  // namespace

MARKED_CASE(completions, "the code editor's completions") {
    Code c(s);
    c.service->syncCompletion.items = {{.label = app("one"), .detail = app("int"), .documentation = app("First.")},
                                       {.label = app("two"), .detail = app("int")}};
    c.caret({1, 0});
    c.editor->triggerCompletion();
    s.frame();
    REQUIRE(c.editor->completionOpen());
    c.popup("code-completion");
    s.check("the list");
}

MARKED_CASE(hover, "the code editor's hover card") {
    Code c(s);
    c.service->syncHover = wb::code::HoverInfo{.text = app("What it is"), .language = "cpp"};
    c.service->publish({{.range = {{0, 0}, {0, 2}},
                         .severity = wb::code::Severity::Warning,
                         .message = app("Unused"),
                         .source = app("lint"),
                         .code = app("W1")}});
    s.frame(1);
    s.check("a diagnostic");
    s.pointer(wb::PointerAction::Move, c.te.rectAt({0, 0})->center());
    s.frame(wb::TextEdit::kHoverSeconds + 0.1);
    REQUIRE(c.editor->hoverOpen());
    c.popup("code-hover");
    s.check("the card");
}

MARKED_CASE(signature, "the code editor's signature help") {
    Code c(s);
    wb::code::SignatureInfo one;
    one.label = app("f(int a, int b)");
    one.documentation = app("Adds.");
    c.service->syncSignature = wb::code::SignatureHelpInfo{.signatures = {one}};
    c.caret({0, 3});
    REQUIRE(c.editor->triggerSignatureHelp());
    s.frame();
    REQUIRE(c.editor->signatureOpen());
    c.popup("code-signature");
    s.check("the hint");
}

MARKED_CASE(codeMenu, "the code editor's menu") {
    Code c(s);
    s.click(c.te.rectAt({0, 0})->center(), 2);
    s.openMenu();
    s.check("the menu");
    s.choose(StringId::CodeMenuGoToDefinition);
    CHECK(c.service->definitions.size() == 1);
}

TEST_CASE("marked language: every string of the code editor is used") {
    const wb::test::marked::Seen seen = wb::test::marked::playAll();
    std::size_t own = 0;
    for (const StringId id : wb::Strings::all()) {
        const std::string_view key = wb::Strings::key(id);
        if (!key.starts_with("code.") && !key.starts_with("code_menu.")) continue;
        ++own;
        CAPTURE(key);
        CHECK_MESSAGE(seen.ids.contains(id), "no scenario shows or speaks this text");
    }
    CHECK(own > 0);
}

TEST_CASE("an app's name for a code editor's popup stays over a language change") {
    wb::test::marked::Seen seen;
    wb::test::marked::Stage s("names", wb::test::marked::Set::While, seen);
    Code c(s);
    c.service->syncCompletion.items = {{.label = app("one")}};
    c.caret({1, 0});
    c.editor->triggerCompletion();
    s.frame();
    wb::Popup& popup = c.popup("code-completion");
    const auto name = [&] { return s.ctx.accessibilityTree()->node({popup.serial(), 0})->info.name; };
    CHECK(name() == "Completions");
    SUBCASE("its accessible name") { popup.setAccessibleName("Completions"); }
    SUBCASE("its label") { popup.setLabel("Completions"); }
    s.ctx.setStrings(wb::test::marked::strings());
    s.frame();
    CHECK(name() == "Completions");
    popup.setAccessibleName("");
    popup.setLabel("");
    s.frame();
    CHECK(name() == s.ctx.strings().get(StringId::CodeCompletionsName));
}
