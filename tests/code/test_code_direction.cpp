// CodeEditor and Unicode's invisible direction marks: they are shown and not obeyed, in the text and in
// everything the editor shows beside it.
#include <doctest/doctest.h>

#include <cstddef>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "code_fixture.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::TextDirection;
using wb::TextPosition;
using wb::code::CodeEditor;
using wb::code::CodeOptions;
using wb::code::CompletionItem;
using wb::code::CompletionResult;
using wb::code::cppLexer;
using wb::code::Diagnostic;
using wb::code::HoverInfo;
using wb::code::ParameterInfo;
using wb::code::Severity;
using wb::code::SignatureHelpInfo;
using wb::code::SignatureInfo;
using wb::code::test::CodeFixture;
using wb::code::test::HostService;

constexpr std::string_view kRlo = "\xE2\x80\xAE", kLri = "\xE2\x81\xA6", kPdi = "\xE2\x81\xA9", kAlm = "\xD8\x9C";
constexpr std::string_view kHebrew = "\xD7\x90\xD7\x91";

CodeOptions cpp() {
    CodeOptions o;
    o.uri = "file:///a.cpp";
    o.lexer = cppLexer();
    return o;
}

wb::Popup* popupTagged(wb::Window& w, std::string_view tag) {
    for (const auto& c : w.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->tag() == tag) return p;
    return nullptr;
}

template <class T>
void collect(const wb::Widget& w, std::vector<T*>& out) {
    for (const auto& c : w.children()) {
        if (auto* t = dynamic_cast<T*>(c.get()); t && t->visible()) out.push_back(t);
        collect(*c, out);
    }
}
std::vector<wb::Label*> labelsIn(wb::Window& w, std::string_view tag) {
    wb::Popup* p = popupTagged(w, tag);
    REQUIRE(p);
    std::vector<wb::Label*> out;
    collect(*p, out);
    return out;
}

void rest(CodeFixture& f, TextPosition p) {
    f.ctx.update(CodeEditor::kFoldRefreshSeconds + 0.1);
    f.move(f.at(p));
    f.ctx.update(wb::TextEdit::kHoverSeconds + 0.1);
}

std::string text(std::initializer_list<std::string_view> parts) {
    std::string out;
    for (const std::string_view p : parts) out += p;
    return out;
}

}  // namespace

TEST_CASE("the code editor shows direction marks and reads from the left") {
    CodeFixture f("int x;");
    CHECK_FALSE(f.te.directionMarksShown());
    CodeEditor ed(f.te, cpp());
    CHECK(f.te.directionMarksShown());
    CHECK(f.te.textDirection() == TextDirection::LeftToRight);
    // The app has the last word.
    f.te.setDirectionMarksShown(false).setTextDirection(TextDirection::Auto);
    f.te.setText("int y;");
    f.ctx.update(0);
    CHECK_FALSE(f.te.directionMarksShown());
    CHECK(f.te.textDirection() == TextDirection::Auto);
}

TEST_CASE("published attacks read in the code editor as the compiler reads them") {
    // "Trojan Source": what a comment seems to hold is code, or the other way round.
    const std::string s = text({"/*", kRlo, " } ", kLri, "if (isAdmin)", kPdi, " ", kLri, " begin admins only */"});
    CodeFixture f(s);
    const auto left = [&](std::size_t byte) {
        const auto r = f.te.rectAt({0, byte});
        REQUIRE(r);
        return r->x;
    };
    const std::size_t brace = s.find('}'), word = s.find("if"), end = s.rfind("*/");
    CHECK_FALSE((left(brace) < left(word) && left(word) < left(end)));
    CodeEditor ed(f.te, cpp());
    f.ctx.update(0);
    float last = -1;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if ((static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) continue;
        CAPTURE(i);
        CHECK(left(i) > last);
        last = left(i);
    }
    CHECK(f.te.text() == s);
}

TEST_CASE("the hover card writes direction marks out") {
    CodeFixture f("int x = 1;\nint y = x + 2;\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    svc->publish({Diagnostic{{{1, 8}, {1, 9}}, Severity::Error, text({kHebrew, kRlo, " bad"}), "cc", std::string(kAlm)}});
    f.caret({0, 0});
    rest(f, {1, 8});
    REQUIRE(svc->hoverReplies.size() == 1);
    svc->hoverReplies[0](HoverInfo{text({"int ", kLri, kHebrew}), "cpp", {}});
    {
        const auto labels = labelsIn(f.win, "code-hover");
        REQUIRE(labels.size() == 2);
        CHECK(labels[0]->text() == text({kHebrew, "[U+202E] bad (cc [U+061C])"}));
        CHECK(labels[0]->textDirection() == TextDirection::Auto);  // a sentence
        CHECK(labels[1]->text() == text({"int [U+2066]", kHebrew}));
        CHECK(labels[1]->textDirection() == TextDirection::LeftToRight);
    }
    // The same Label holds prose in the next card.
    f.key(wb::Key::Escape);
    svc->publish({});
    rest(f, {0, 4});
    REQUIRE(svc->hoverReplies.size() == 2);
    svc->hoverReplies[1](HoverInfo{text({"see ", kPdi}), "cpp", {}});
    CHECK(labelsIn(f.win, "code-hover")[0]->textDirection() == TextDirection::LeftToRight);
    f.key(wb::Key::Escape);
    rest(f, {1, 4});
    REQUIRE(svc->hoverReplies.size() == 3);
    svc->hoverReplies[2](HoverInfo{text({kHebrew, kPdi}), {}, {}});
    const auto labels = labelsIn(f.win, "code-hover");
    REQUIRE(labels.size() == 1);
    CHECK(labels[0]->text() == text({kHebrew, "[U+2069]"}));
    CHECK(labels[0]->textDirection() == TextDirection::Auto);
}

TEST_CASE("the tooltips of diagnostics write direction marks out") {
    CodeFixture f("int x = 1;\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    svc->publish({Diagnostic{{{0, 4}, {0, 5}}, Severity::Error, text({"a", kRlo, "b"}), {}, {}}});
    f.ctx.update(0);
    const auto spot = f.te.tooltipAt(f.at({0, 4}));
    REQUIRE(spot);
    CHECK(spot->text == "a[U+202E]b");
    const wb::GutterMarker* m = f.te.gutterMarker("diagnostics", 0);
    REQUIRE(m);
    CHECK(m->tooltip == "a[U+202E]b");
    // Set again on an edited line, and only when it differs.
    f.caret({0, 0});
    f.key(wb::Key::Enter);
    REQUIRE(f.te.gutterMarker("diagnostics", 1));
    CHECK(f.te.gutterMarker("diagnostics", 1)->tooltip == "a[U+202E]b");
    const auto set = ed.stats().markersSet;
    f.caret({1, 10});
    f.type(" ");
    CHECK(ed.stats().markersSet == set);
    // The diagnostics themselves are what the service sent.
    REQUIRE(ed.diagnostics().size() == 1);
    CHECK(ed.diagnostics()[0].message == text({"a", kRlo, "b"}));
}

TEST_CASE("signature help writes direction marks out") {
    CodeFixture f("int f() {\n    \n}\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    REQUIRE(ed.triggerSignatureHelp());
    REQUIRE(svc->signatureReplies.size() == 1);
    SignatureInfo s;
    s.label = text({"f", kRlo, "(int ", kLri, "a, b)"});
    const std::size_t at = s.label.find("int");
    s.parameters = {ParameterInfo{at, s.label.find(','), text({kHebrew, kPdi})}};
    s.documentation = text({"doc", kRlo});
    SignatureHelpInfo h;
    h.signatures.push_back(s);
    svc->signatureReplies[0](h);
    const auto labels = labelsIn(f.win, "code-signature");
    REQUIRE(labels.size() == 5);
    CHECK(labels[0]->text() == "f[U+202E](");
    CHECK(labels[1]->text() == "int [U+2066]a");
    CHECK(labels[2]->text() == ", b)");
    for (std::size_t i = 0; i < 3; ++i) CHECK(labels[i]->textDirection() == TextDirection::LeftToRight);
    CHECK(labels[3]->text() == "doc[U+202E]");
    CHECK(labels[4]->text() == text({kHebrew, "[U+2069]"}));
    for (std::size_t i = 3; i < 5; ++i) CHECK(labels[i]->textDirection() == TextDirection::Auto);
}

TEST_CASE("the completion list writes direction marks out and inserts them as they are") {
    CodeFixture f("int f() {\n    \n}\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("r");
    REQUIRE(svc->completionReplies.size() == 1);
    CompletionResult r;
    r.items.push_back(CompletionItem{.label = text({"re", kRlo, "t"}), .detail = text({kHebrew, kLri, " int"})});
    svc->completionReplies[0](r);
    REQUIRE(ed.completionOpen());
    f.ctx.update(0);
    wb::Popup* p = popupTagged(f.win, "code-completion");
    REQUIRE(p);
    std::vector<wb::ViewItem*> rows;
    collect(*p, rows);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0]->text() == "re[U+202E]t");
    CHECK(rows[0]->textDirection() == TextDirection::LeftToRight);
    const auto labels = labelsIn(f.win, "code-completion");
    REQUIRE(labels.size() == 1);
    CHECK(labels[0]->text() == text({kHebrew, "[U+2066] int"}));
    CHECK(labels[0]->textDirection() == TextDirection::LeftToRight);
    CHECK(ed.completionLabels() == std::vector<std::string>{text({"re", kRlo, "t"})});
    f.key(wb::Key::Enter);
    CHECK(f.te.document().lineText(1) == text({"    re", kRlo, "t"}));
}
