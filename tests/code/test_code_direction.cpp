// CodeEditor and Unicode's invisible direction marks: they are shown and not obeyed, in the text and in
// everything the editor shows beside it.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "code_fixture.hpp"
#include "painted_text.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::TextDirection;
using wb::TextPosition;
using wb::code::CodeEditor;
using wb::code::CodeOptions;
using wb::code::CodePart;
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

namespace {

// A hover card over an editor whose glyphs tell their letters. Hebrew letters show as capitals.
struct Card {
    CodeFixture f{"int x = 1;\n"};
    std::shared_ptr<HostService> svc = std::make_shared<HostService>();
    CodeEditor ed{f.te, cpp()};

    explicit Card(const HoverInfo& h) {
        f.ctx.setFontProvider(std::make_unique<wb::test::NamedGlyphs>());
        // Lines of 18: a whole number, as the real fonts have.
        const auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
        theme->rule({"Label"}, {.fontSize = 15.f});
        f.ctx.setTheme(theme);
        ed.addService(svc);
        f.caret({0, 0});
        rest(f, {0, 4});
        REQUIRE(svc->hoverReplies.size() == 1);
        svc->hoverReplies[0](h);
        f.ctx.update(1);
        f.ctx.update(1);
        REQUIRE(ed.hoverOpen());
    }
    wb::Label& label() {
        const auto labels = labelsIn(f.win, "code-hover");
        REQUIRE(labels.size() == 1);
        return *labels[0];
    }
    std::vector<std::string> rows() { return wb::test::paintedRows(f.ctx.paintWindow(f.win), label().bounds()); }
};

HoverInfo mixed(std::string text, std::vector<CodePart> parts) {
    HoverInfo h;
    h.text = std::move(text);
    h.codeParts = std::move(parts);
    return h;
}

using Rows = std::vector<std::string>;

}  // namespace

TEST_CASE("the code in a hover beside prose reads from the left, and the prose as its letters do") {
    // Code, prose, code, prose. Each line starts with a Hebrew letter.
    const std::string code = text({kHebrew, " = b + 1;"}), prose = text({kHebrew, " the docs"});
    const std::string all = code + "\n" + prose + "\n\n" + code + "\n" + prose;
    const std::size_t second = all.rfind(code);
    const std::vector<CodePart> parts{{0, code.size() + 1}, {second, second + code.size() + 1}};
    // As an app that says nothing about its text has it.
    CHECK(Card(mixed(all, {})).rows() == Rows{";b+1=BA", "thedocsBA", ";b+1=BA", "thedocsBA"});
    const Rows want{"BA=b+1;", "thedocsBA", "BA=b+1;", "thedocsBA"};
    Card card(mixed(all, parts));
    CHECK(card.rows() == want);
    CHECK(card.label().text() == all);  // one Label with the whole text, for assistive technology too
    // Parts in any order, that overlap, reach past the end or hold a piece of a line.
    CHECK(Card(mixed(all, {{second + 3, 100000}, {3, 5}, {4, 6}, {7, 7}, {900, 901}})).rows() ==
          Rows{"BA=b+1;", "thedocsBA", "BA=b+1;", "BAthedocs"});
    // All of it code.
    CHECK(Card(mixed(code + "\n" + code, {{0, 100000}})).rows() == Rows{"BA=b+1;", "BA=b+1;"});
    // Its line breaks written the other way.
    CHECK(Card(mixed(code + "\r\n" + prose, {{0, code.size()}})).rows() == Rows{"BA=b+1;", "thedocsBA"});
}

TEST_CASE("telling the code in a hover changes nothing else about it") {
    // Longer than the card is wide and high, with empty lines, so it wraps and scrolls.
    std::string all;
    std::vector<CodePart> parts;
    for (int i = 0; i < 12; ++i) {
        const std::size_t from = all.size();
        for (int k = 0; k < 9; ++k) all += "value_of(argument) + ";
        all += "\n\n    b;\n";
        parts.push_back({from, all.size()});
        all += i % 2 == 0 ? "\n" : "";
        for (int k = 0; k < 9; ++k) all += "what it is for, ";
        all += "\n";
    }
    all.pop_back();
    Card plain(mixed(all, {})), told(mixed(all, parts));
    CHECK(told.label().bounds() == plain.label().bounds());
    CHECK(told.label().text() == plain.label().text());
    CHECK(told.label().bounds().h > CodeEditor::kCardMaxHeight);
    wb::Popup *a = popupTagged(plain.f.win, "code-hover"), *b = popupTagged(told.f.win, "code-hover");
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->bounds() == b->bounds());
    const Rows rows = told.rows();
    CHECK(rows.size() > 12);
    CHECK(rows == plain.rows());
    CHECK(told.f.win.contentHash() == plain.f.win.contentHash());
}

TEST_CASE("the code in a signature's documentation reads from the left") {
    CodeFixture f("int f() {\n    \n}\n");
    f.ctx.setFontProvider(std::make_unique<wb::test::NamedGlyphs>());
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    REQUIRE(ed.triggerSignatureHelp());
    REQUIRE(svc->signatureReplies.size() == 1);
    const std::string code = text({kHebrew, " = b;"}), doc = text({kHebrew, " doc\n"}) + code;
    SignatureInfo s;
    s.label = "f(int a)";
    s.documentation = doc;
    s.documentationCode = {{doc.size() - code.size(), doc.size()}};
    s.parameters = {ParameterInfo{2, 7, code + "\n" + text({kHebrew, " doc"}), {{0, code.size()}}}};
    SignatureHelpInfo h;
    h.signatures.push_back(s);
    svc->signatureReplies[0](h);
    f.ctx.update(1);
    f.ctx.update(1);
    const auto labels = labelsIn(f.win, "code-signature");
    REQUIRE(labels.size() == 5);
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    CHECK(wb::test::paintedRows(dl, labels[3]->bounds()) == Rows{"docBA", "BA=b;"});
    CHECK(wb::test::paintedRows(dl, labels[4]->bounds()) == Rows{"BA=b;", "docBA"});
}

TEST_CASE("the code editor stays") {
    // The same steps in a window of either direction: what is drawn is the same, moved with the editor's box.
    const auto run = [](wb::LayoutDirection d) {
        CodeFixture f("int f(int a) {\n    return a + 1;\n}\n// " + text({kHebrew}) + "\nint value = f(2);\n");
        f.ctx.setLayoutDirection(d);
        auto svc = std::make_shared<HostService>();
        CodeEditor ed(f.te, cpp());
        ed.addService(svc);
        f.te.setLineNumbers(true);
        f.ctx.update(1);
        f.ctx.update(1);
        std::vector<std::string> shots;
        const auto shot = [&] {
            const wb::Rect box = f.te.bounds();
            const wb::DrawList& dl = f.ctx.paintWindow(f.win);
            std::string out;
            for (const wb::Vertex& v : dl.vertices)
                out += std::to_string(std::lround((v.pos.x - box.x) * 16)) + "," +
                       std::to_string(std::lround((v.pos.y - box.y) * 16)) + "," + std::to_string(v.color) + " ";
            shots.push_back(out);
        };
        CHECK(f.te.layoutDirection() == wb::LayoutDirection::LeftToRight);
        shot();
        f.caret({1, 4});
        f.ctx.update(1);
        shot();
        f.te.setSelection({{0, 4}, {1, 8}});
        f.ctx.update(0);
        shot();
        f.te.openFind(true);
        f.ctx.update(0);
        shot();
        f.te.closeFind();
        f.caret({1, 4});
        REQUIRE(ed.triggerSignatureHelp());
        REQUIRE(svc->signatureReplies.size() == 1);
        SignatureInfo s;
        s.label = "f(int a)";
        s.documentation = "what it does";
        s.parameters = {ParameterInfo{2, 7, "a number", {}}};
        SignatureHelpInfo h;
        h.signatures.push_back(s);
        svc->signatureReplies[0](h);
        f.ctx.update(1);
        f.ctx.update(1);
        shot();
        return shots;
    };
    const auto ltr = run(wb::LayoutDirection::LeftToRight), rtl = run(wb::LayoutDirection::RightToLeft);
    REQUIRE(ltr.size() == rtl.size());
    for (std::size_t i = 0; i < ltr.size(); ++i) {
        CAPTURE(i);
        CHECK(ltr[i].size() > 1000);
        CHECK(ltr[i] == rtl[i]);
    }
}

TEST_CASE("an app can turn the code editor round") {
    CodeFixture f("int a;\n");
    f.ctx.setLayoutDirection(wb::LayoutDirection::RightToLeft);
    CodeEditor ed(f.te, cpp());
    f.te.setLayoutDirection(wb::LayoutDirection::RightToLeft);
    f.ctx.update(1);
    const auto r = f.te.rectAt({0, 5});
    REQUIRE(r);
    CHECK(r->x > f.te.bounds().center().x);
}

TEST_CASE("the signature hint of an editor that an app turns round stands at its right edge, its code as it reads") {
    for (const bool round : {false, true}) {
        CAPTURE(round);
        CodeFixture f("int f() {\n    \n}\n");
        f.ctx.setFontProvider(std::make_unique<wb::test::NamedGlyphs>());
        const auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
        theme->rule({"Label"}, {.fontSize = 15.f});
        f.ctx.setTheme(theme);
        auto svc = std::make_shared<HostService>();
        CodeEditor ed(f.te, cpp());
        ed.addService(svc);
        if (round) {
            f.ctx.setLayoutDirection(wb::LayoutDirection::RightToLeft);
            f.te.setLayoutDirection(wb::LayoutDirection::RightToLeft);
        }
        f.ctx.update(0);
        f.caret({1, 4});
        REQUIRE(ed.triggerSignatureHelp());
        REQUIRE(svc->signatureReplies.size() == 1);
        SignatureInfo s;
        s.label = "f(int first, " + std::string(40, 'x') + ")";
        s.parameters = {ParameterInfo{2, 11, "", {}}};
        const std::string code = "a = b;";
        s.documentation = code + "\nthe docs, which are a good deal longer than the code of the hint is, all of it in one line";
        s.documentationCode = {{0, code.size()}};
        SignatureHelpInfo h;
        h.signatures.push_back(s);
        svc->signatureReplies[0](h);
        f.ctx.update(1);
        f.ctx.update(1);
        const auto labels = labelsIn(f.win, "code-signature");
        REQUIRE(labels.size() == 4);
        labels[3]->setStylePatch(wb::StylePatch{.padding = wb::Insets{30, 0, 4, 0}});
        f.ctx.update(0);
        const wb::Rect row = labels[0]->parent()->bounds(), before = labels[0]->bounds(), param = labels[1]->bounds(),
                       after = labels[2]->bounds(), doc = labels[3]->bounds();
        // The parts follow one another from the left in both.
        CHECK(param.x == doctest::Approx(before.x + before.w));
        if (after.y == param.y) CHECK(after.x == doctest::Approx(param.x + param.w));
        const float end = after.y == param.y ? after.x + after.w : param.x + param.w;
        if (round) CHECK(end == doctest::Approx(row.x + row.w));
        else CHECK(before.x == doctest::Approx(row.x));
        // The documentation keeps clear of the padding, whose left is at its right side then.
        float left = 1e6f, right = 0;
        const wb::DrawList& dl = f.ctx.paintWindow(f.win);
        for (const wb::DrawCmd& c : dl.commands)
            for (std::uint32_t i = c.indexOffset; c.texture == wb::test::NamedGlyphs::kAtlas && i < c.indexOffset + c.indexCount; ++i)
                // Its first glyphs' upper edge is left out: the hint's code ends about there.
                if (const wb::Vec2 p = dl.vertices[dl.indices[i]].pos; p.y > doc.y + 10 && p.y < doc.y + doc.h - 1) {
                    left = std::min(left, p.x);
                    right = std::max(right, p.x);
                }
        if (round) CHECK(std::abs(right - (doc.x + doc.w - 30)) <= 1);
        else CHECK(std::abs(left - (doc.x + 30)) <= 1);
    }
}
