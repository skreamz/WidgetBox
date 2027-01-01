#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "code_fixture.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// CodeEditor's hover card, signature help, go-to-definition and formatting, all through the
// language services; their staleness, their Escape order and their popups' lifetime.

namespace {

using wb::Key;
using wb::TextPosition;
using wb::TextRange;
using wb::TextSelection;
using wb::code::CodeEditor;
using wb::code::CodeOptions;
using wb::code::CompletionItem;
using wb::code::CompletionResult;
using wb::code::cppLexer;
using wb::code::Diagnostic;
using wb::code::HoverInfo;
using wb::code::Location;
using wb::code::ParameterInfo;
using wb::code::Severity;
using wb::code::SignatureHelpInfo;
using wb::code::SignatureInfo;
using wb::code::test::CodeFixture;
using wb::code::test::HostService;

constexpr const char* kUri = "file:///a.cpp";

CodeOptions cpp() {
    CodeOptions o;
    o.uri = kUri;
    o.lexer = cppLexer();
    return o;
}

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

wb::Popup* popupTagged(wb::Window& w, std::string_view tag) {
    for (const auto& c : w.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->tag() == tag) return p;
    return nullptr;
}

std::size_t popupsTagged(wb::Window& w, std::string_view tag) {
    std::size_t n = 0;
    for (const auto& c : w.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->tag() == tag) ++n;
    return n;
}

bool openTagged(wb::Window& w, std::string_view tag) {
    wb::Popup* p = popupTagged(w, tag);
    return p && p->isOpen();
}

void collectLabels(const wb::Widget& w, std::vector<wb::Label*>& out) {
    for (const auto& c : w.children()) {
        if (auto* l = dynamic_cast<wb::Label*>(c.get())) out.push_back(l);
        collectLabels(*c, out);
    }
}

// The visible Labels of a popup, in order.
std::vector<wb::Label*> shownLabels(const wb::Widget& w) {
    std::vector<wb::Label*> all, out;
    collectLabels(w, all);
    for (wb::Label* l : all)
        if (l->visible()) out.push_back(l);
    return out;
}

std::vector<std::string> texts(const std::vector<wb::Label*>& ls) {
    std::vector<std::string> out;
    for (const wb::Label* l : ls) out.push_back(l->text());
    return out;
}

// The signature hint's three label parts: the active parameter's Label and its siblings.
std::vector<wb::Label*> signatureRow(wb::Window& w) {
    wb::Popup* p = popupTagged(w, "code-signature");
    REQUIRE(p);
    std::vector<wb::Label*> all, out;
    collectLabels(*p, all);
    for (wb::Label* l : all)
        if (l->tag() == "active-parameter")
            for (const auto& c : l->parent()->children())
                if (auto* x = dynamic_cast<wb::Label*>(c.get())) out.push_back(x);
    return out;
}

void collectItems(const wb::Widget& w, std::vector<wb::MenuItem*>& out) {
    for (const auto& c : w.children()) {
        if (auto* it = dynamic_cast<wb::MenuItem*>(c.get())) out.push_back(it);
        collectItems(*c, out);
    }
}

wb::MenuItem* itemNamed(const wb::Menu& m, std::string_view text) {
    std::vector<wb::MenuItem*> items;
    collectItems(m, items);
    for (wb::MenuItem* it : items)
        if (it->text() == text) return it;
    return nullptr;
}

void rightClick(CodeFixture& f, wb::Vec2 p) {
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p, 2, 0, 1, {}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p, 2, 0, 0, {}});
    f.ctx.update(0);
}

// Rests the pointer on p until the TextEdit reports the hover. Pending work settles first (the
// fold refresh after an edit changes the view, which ends a rest).
void rest(CodeFixture& f, TextPosition p) {
    f.ctx.update(CodeEditor::kFoldRefreshSeconds + 0.1);
    f.move(f.at(p));
    f.ctx.update(wb::TextEdit::kHoverSeconds + 0.1);
}

SignatureHelpInfo twoInts(std::size_t active) {
    SignatureHelpInfo h;
    SignatureInfo s;
    s.label = "f(int a, int b)";
    s.parameters = {ParameterInfo{2, 7, {}}, ParameterInfo{9, 14, {}}};
    h.signatures.push_back(std::move(s));
    h.activeParameter = active;
    return h;
}

HoverInfo hoverText(std::string text, std::string language = {}) {
    HoverInfo h;
    h.text = std::move(text);
    h.language = std::move(language);
    return h;
}

constexpr const char* kHoverText = "int x = 1;\nint y = x + 2;\nint z = y;\n";

}  // namespace

// ---- hover ----------------------------------------------------------------------------------------

TEST_CASE("hover asks the services and shows diagnostics first") {
    CodeFixture f(kHoverText);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    svc->publish({Diagnostic{{{1, 8}, {1, 9}}, Severity::Error, "x is shadowed", {}, {}}});
    f.caret({0, 0});
    rest(f, {1, 8});
    REQUIRE(svc->hovers.size() == 1);
    CHECK(svc->hovers[0].position == TextPosition{1, 8});
    CHECK(svc->hovers[0].doc == ed.documentInfo());
    CHECK(svc->hovers[0].revision == f.te.document().revision());
    // The diagnostics at once.
    REQUIRE(ed.hoverOpen());
    wb::Popup* card = popupTagged(f.win, "code-hover");
    REQUIRE(card);
    CHECK_FALSE(card->dismissible());
    CHECK(texts(shownLabels(*card)) == std::vector<std::string>{"x is shadowed"});
    // Then the answer.
    svc->hoverReplies[0](hoverText("int x"));
    const auto labels = shownLabels(*card);
    REQUIRE(labels.size() == 2);
    CHECK(labels[0]->text() == "x is shadowed");
    CHECK(labels[0]->tag() == "code-hover-diagnostic");
    CHECK(labels[1]->text() == "int x");
    CHECK(labels[1]->wrap());
    f.ctx.update(0);
    const wb::Rect word = *f.te.rectAt({1, 8});
    CHECK(card->bounds().x == doctest::Approx(word.x));
    CHECK(card->bounds().y == doctest::Approx(word.y + word.h + card->gap()));
    CHECK(card->bounds().w <= CodeEditor::kCardMaxWidth);
}

TEST_CASE("hover answers join in priority order and code-only answers use the code font") {
    CodeFixture f(kHoverText);
    auto low = std::make_shared<HostService>();
    auto high = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(low, 1);
    ed.addService(high, 5);
    f.caret({0, 0});
    rest(f, {1, 4});
    REQUIRE(low->hovers.size() == 1);
    REQUIRE(high->hovers.size() == 1);
    low->hoverReplies[0](hoverText("from low"));
    REQUIRE(ed.hoverOpen());
    high->hoverReplies[0](hoverText("int y", "cpp"));
    const auto labels = shownLabels(*popupTagged(f.win, "code-hover"));
    REQUIRE(labels.size() == 2);
    CHECK(labels[0]->text() == "int y");
    CHECK(labels[0]->tag() == "code-hover-code");
    CHECK(labels[1]->text() == "from low");
    CHECK(labels[1]->tag().empty());
}

TEST_CASE("a hover reply after the hover ended is stale") {
    CodeFixture f(kHoverText);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({0, 0});
    rest(f, {1, 4});
    REQUIRE(svc->hoverReplies.size() == 1);
    int cancelled = 0;
    svc->hoverReplies[0].onStale([&cancelled] { ++cancelled; });
    f.move(f.at({2, 4}));  // another cluster: the hover ends
    f.ctx.update(0);
    CHECK(cancelled == 1);
    CHECK(svc->hoverReplies[0].stale());
    svc->hoverReplies[0](hoverText("int y"));
    CHECK_FALSE(ed.hoverOpen());
    CHECK_FALSE(openTagged(f.win, "code-hover"));
}

TEST_CASE("an empty hover opens nothing") {
    CodeFixture f(kHoverText);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({0, 0});
    rest(f, {1, 4});
    REQUIRE(svc->hoverReplies.size() == 1);
    SUBCASE("nullopt") { svc->hoverReplies[0](std::nullopt); }
    SUBCASE("an empty text") { svc->hoverReplies[0](hoverText("")); }
    CHECK_FALSE(ed.hoverOpen());
    CHECK_FALSE(openTagged(f.win, "code-hover"));
}

TEST_CASE("the card stays open while the pointer is over it and closes after kHoverCloseSeconds otherwise") {
    CodeFixture f(kHoverText);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({0, 0});
    rest(f, {1, 4});
    svc->hoverReplies[0](hoverText("int y"));
    f.ctx.update(0);
    REQUIRE(ed.hoverOpen());
    wb::Popup* card = popupTagged(f.win, "code-hover");
    REQUIRE(card);
    SUBCASE("the pointer moves onto the card") {
        f.move(card->bounds().center());
        f.ctx.update(CodeEditor::kHoverCloseSeconds + 0.1);
        CHECK(ed.hoverOpen());
        f.ctx.update(1);
        CHECK(ed.hoverOpen());
        // Leaving it closes it kHoverCloseSeconds later.
        f.move({590, 390});
        f.ctx.update(CodeEditor::kHoverCloseSeconds / 2);
        CHECK(ed.hoverOpen());
        f.ctx.update(CodeEditor::kHoverCloseSeconds / 2 + 0.05);
        CHECK_FALSE(ed.hoverOpen());
    }
    SUBCASE("the pointer moves on over the text") {
        // Off the card's range (TextEdit::pointerMoved): it closes kHoverCloseSeconds later.
        f.move({590, 390});
        f.ctx.update(CodeEditor::kHoverCloseSeconds / 2);
        CHECK(ed.hoverOpen());
        f.ctx.update(CodeEditor::kHoverCloseSeconds / 2 + 0.05);
        CHECK_FALSE(ed.hoverOpen());
        CHECK_FALSE(card->isOpen());
    }
    SUBCASE("typing closes it at once") {
        f.type("q");
        CHECK_FALSE(ed.hoverOpen());
    }
    SUBCASE("blur closes it at once") {
        auto& other = f.win.root().add<wb::TextField>();
        other.focus();
        f.ctx.update(0);
        CHECK_FALSE(ed.hoverOpen());
    }
}

TEST_CASE("the hover card opens above the word when the caret is on a later line") {
    CodeFixture f("int a;\nint b;\nint c;\nint d;\nint e;\nint x = 1;\nint y = x + 2;\nint z = y;\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({7, 0});
    rest(f, {6, 4});
    svc->hoverReplies[0](hoverText("int y"));
    f.ctx.update(0);
    wb::Popup* card = popupTagged(f.win, "code-hover");
    REQUIRE(card);
    REQUIRE(card->isOpen());
    const wb::Rect word = *f.te.rectAt({6, 4});
    CHECK(card->bounds().y + card->bounds().h == doctest::Approx(word.y - card->gap()));
    const wb::Rect caret = *f.te.caretRect();
    CHECK(card->bounds().y + card->bounds().h <= caret.y);
}

TEST_CASE("code: a modifier alone keeps the hover card") {
    CodeFixture f(kHoverText);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({0, 0});
    rest(f, {1, 8});
    REQUIRE(svc->hoverReplies.size() == 1);
    svc->hoverReplies[0](hoverText("int x"));
    f.ctx.update(0);
    REQUIRE(ed.hoverOpen());
    for (const Key k : {Key::LeftShift, Key::RightShift, Key::LeftCtrl, Key::RightCtrl, Key::LeftAlt, Key::RightAlt,
                        Key::LeftSuper, Key::RightSuper, Key::CapsLock, Key::NumLock, Key::Unknown}) {
        f.key(k);
        CHECK(ed.hoverOpen());
    }
    f.key(Key::Left);
    CHECK_FALSE(ed.hoverOpen());
}

TEST_CASE("nextDiagnostic shows its messages in the card") {
    CodeFixture f(kHoverText);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    svc->publish({Diagnostic{{{1, 8}, {1, 9}}, Severity::Warning, "first", "lint", {}},
                  Diagnostic{{{1, 8}, {1, 13}}, Severity::Error, "second", {}, {}}});
    f.caret({0, 0});
    f.key(Key::F8);
    CHECK(f.te.caret() == TextPosition{1, 8});
    REQUIRE(ed.hoverOpen());
    wb::Popup* card = popupTagged(f.win, "code-hover");
    REQUIRE(card);
    CHECK(texts(shownLabels(*card)) == std::vector<std::string>{"first (lint)", "second"});
    CHECK(svc->hovers.empty());
    SUBCASE("the next key closes it") {
        f.key(Key::Right);
        CHECK_FALSE(ed.hoverOpen());
    }
    SUBCASE("an edit closes it") {
        f.type("q");
        CHECK_FALSE(ed.hoverOpen());
    }
    SUBCASE("a selection change by input closes it") {
        f.click(f.at({0, 2}));
        CHECK_FALSE(ed.hoverOpen());
    }
    SUBCASE("F8 again moves it") {
        svc->publish({Diagnostic{{{1, 8}, {1, 9}}, Severity::Warning, "first", {}, {}},
                      Diagnostic{{{2, 4}, {2, 5}}, Severity::Error, "third", {}, {}}});
        f.key(Key::F8);
        CHECK(f.te.caret() == TextPosition{2, 4});
        REQUIRE(ed.hoverOpen());
        CHECK(texts(shownLabels(*card)) == std::vector<std::string>{"third"});
    }
}

// ---- signature help -------------------------------------------------------------------------------

namespace {

constexpr const char* kCallText = "int f(int a, int b);\nint main() {\n    \n}\nint g();\n";

std::shared_ptr<HostService> signatureService() {
    auto svc = std::make_shared<HostService>();
    svc->featureSet = wb::code::FeatureSignatureHelp | wb::code::FeatureHover;
    return svc;
}

}  // namespace

TEST_CASE("signature help opens above the caret and highlights the active parameter") {
    CodeFixture f(kCallText);
    auto svc = signatureService();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 4});
    f.type("f");
    CHECK(svc->signatures.empty());
    f.type("(");
    REQUIRE(svc->signatures.size() == 1);
    CHECK(svc->signatures[0].position == TextPosition{2, 6});
    CHECK_FALSE(ed.signatureOpen());
    svc->signatureReplies[0](twoInts(0));
    REQUIRE(ed.signatureOpen());
    f.ctx.update(0);
    wb::Popup* hint = popupTagged(f.win, "code-signature");
    REQUIRE(hint);
    const wb::Rect caret = *f.te.caretRect();
    CHECK(hint->bounds().y + hint->bounds().h == doctest::Approx(caret.y - hint->gap()));
    CHECK(hint->bounds().x == doctest::Approx(caret.x));
    auto row = signatureRow(f.win);
    REQUIRE(row.size() == 3);
    CHECK(row[0]->text() == "f(");
    CHECK(row[1]->text() == "int a");
    CHECK(row[1]->tag() == "active-parameter");
    CHECK(row[2]->text() == ", int b)");
    f.type("1");
    REQUIRE(svc->signatures.size() == 2);
    CHECK(svc->signatureReplies[0].stale());
    f.type(",");
    REQUIRE(svc->signatures.size() == 3);
    CHECK(svc->signatureReplies[1].stale());
    svc->signatureReplies[1](twoInts(0));  // superseded: nothing
    svc->signatureReplies[2](twoInts(1));
    row = signatureRow(f.win);
    REQUIRE(row.size() == 3);
    CHECK(row[0]->text() == "f(int a, ");
    CHECK(row[1]->text() == "int b");
    CHECK(row[2]->text() == ")");
    f.ctx.update(0);
    CHECK(hint->bounds().x == doctest::Approx(f.te.caretRect()->x));
}

TEST_CASE("signature help shows the documentation and the highest-priority non-empty answer") {
    CodeFixture f(kCallText);
    auto high = signatureService();
    auto low = signatureService();
    CodeEditor ed(f.te, cpp());
    ed.addService(high, 5);
    ed.addService(low, 1);
    f.caret({2, 4});
    CHECK(ed.triggerSignatureHelp());
    REQUIRE(high->signatures.size() == 1);
    REQUIRE(low->signatures.size() == 1);
    SignatureHelpInfo documented = twoInts(1);
    documented.signatures[0].documentation = "Adds.";
    documented.signatures[0].parameters[1].documentation = "The second.";
    low->signatureReplies[0](documented);
    CHECK_FALSE(ed.signatureOpen());  // the higher one has not answered
    high->signatureReplies[0](SignatureHelpInfo{});
    REQUIRE(ed.signatureOpen());
    wb::Popup* hint = popupTagged(f.win, "code-signature");
    REQUIRE(hint);
    CHECK(texts(shownLabels(*hint)) == std::vector<std::string>{"f(int a, ", "int b", ")", "Adds.", "The second."});
    std::vector<wb::Label*> all;
    collectLabels(*hint, all);
    std::size_t docs = 0;
    for (wb::Label* l : all)
        if (l->tag() == "code-signature-doc") ++docs;
    CHECK(docs == 2);
}

TEST_CASE("signature help closes on Escape, on an empty answer and when the caret leaves the line") {
    CodeFixture f(kCallText);
    auto svc = signatureService();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 4});
    f.type("f");
    f.type("(");
    svc->signatureReplies[0](twoInts(0));
    REQUIRE(ed.signatureOpen());
    SUBCASE("Escape") {
        f.type("1");
        int cancelled = 0;
        svc->signatureReplies[1].onStale([&cancelled] { ++cancelled; });
        f.key(Key::Escape);
        CHECK_FALSE(ed.signatureOpen());
        CHECK(cancelled == 1);
        CHECK(f.te.document().lineText(2) == "    f(1)");
        // The session is over: typing asks nothing more.
        f.type("2");
        CHECK(svc->signatures.size() == 2);
    }
    SUBCASE("an empty answer") {
        f.type("1");
        svc->signatureReplies[1](std::nullopt);
        CHECK_FALSE(ed.signatureOpen());
        f.type("2");
        CHECK(svc->signatures.size() == 2);
    }
    SUBCASE("the caret leaves the line") {
        f.type("1");
        int cancelled = 0;
        svc->signatureReplies[1].onStale([&cancelled] { ++cancelled; });
        f.key(Key::Down);
        CHECK_FALSE(ed.signatureOpen());
        CHECK(cancelled == 1);
    }
    SUBCASE("a typed ')' hides it until an answer shows it again") {
        f.type("1");
        f.type(")");  // types over the paired closer
        CHECK(f.te.document().lineText(2) == "    f(1)");
        CHECK_FALSE(ed.signatureOpen());
        REQUIRE(svc->signatures.size() == 3);
        SUBCASE("still in an outer call") {
            svc->signatureReplies[2](twoInts(1));
            CHECK(ed.signatureOpen());
        }
        SUBCASE("out of every call") {
            svc->signatureReplies[2](std::nullopt);
            CHECK_FALSE(ed.signatureOpen());
            f.type(";");
            CHECK(svc->signatures.size() == 3);
        }
    }
}

// ---- go-to-definition -----------------------------------------------------------------------------

namespace {

std::string definitionText() {
    std::string text = "// defs\n\nint target = 1;\n";
    for (int i = 3; i < 200; ++i) text += "    call(target);\n";
    return text;
}

constexpr TextRange kDef{{2, 4}, {2, 10}};

}  // namespace

TEST_CASE("go-to-definition jumps within the document") {
    CodeFixture f(definitionText());
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({150, 0});
    REQUIRE_FALSE(f.te.rectAt(kDef.start));
    SUBCASE("F12") {
        f.te.setSelection(caretAt(150, 11));
        f.key(Key::F12);
    }
    SUBCASE("Primary+click") {
        f.click(f.at({150, 11}), {.ctrl = true});
        CHECK(f.te.caret() == TextPosition{150, 0});  // consumed: the caret stays
    }
    SUBCASE("the context menu") {
        rightClick(f, f.at({150, 11}));
        wb::Menu* menu = f.te.contextMenu();
        REQUIRE(menu);
        REQUIRE(menu->isOpen());
        wb::MenuItem* item = itemNamed(*menu, "Go to Definition");
        REQUIRE(item);
        f.click(item->bounds().center());
    }
    REQUIRE(svc->definitions.size() == 1);
    CHECK(svc->definitions[0].position.line == 150);
    CHECK(svc->definitions[0].position.column >= 9);
    CHECK(svc->definitions[0].position.column <= 15);
    svc->definitionReplies[0](std::vector<Location>{{kUri, kDef}});
    CHECK(f.te.selections() == std::vector<TextSelection>{{kDef.start, kDef.end}});
    f.ctx.update(0);
    CHECK(f.te.rectAt(kDef.start));
}

TEST_CASE("a stale definition reply after a caret move does nothing") {
    CodeFixture f(definitionText());
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({150, 11});
    f.key(Key::F12);
    REQUIRE(svc->definitions.size() == 1);
    int cancelled = 0;
    svc->definitionReplies[0].onStale([&cancelled] { ++cancelled; });
    SUBCASE("a caret moved by input") {
        f.key(Key::Right);
        CHECK(cancelled == 1);
    }
    SUBCASE("a caret moved by code") { f.te.setSelection(caretAt(150, 12)); }
    SUBCASE("an edit") {
        f.te.applyEdits({{{{150, 0}, {150, 0}}, " "}});
        f.ctx.update(0);  // the on-stale callback runs after the edit call (posted)
        CHECK(cancelled == 1);
    }
    const std::vector<TextSelection> before = f.te.selections();
    svc->definitionReplies[0](std::vector<Location>{{kUri, kDef}});
    CHECK(f.te.selections() == before);
}

TEST_CASE("a definition in another document is reported") {
    CodeFixture f(definitionText());
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    std::vector<Location> reported;
    ed.onDefinitionRequested([&reported](const Location& l) { reported.push_back(l); });
    f.caret({150, 11});
    f.key(Key::F12);
    REQUIRE(svc->definitions.size() == 1);
    const Location other{"file:///b.hpp", {{7, 2}, {7, 8}}};
    svc->definitionReplies[0](std::vector<Location>{other});
    REQUIRE(reported.size() == 1);
    CHECK(reported[0].uri == other.uri);
    CHECK(reported[0].range == other.range);
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(150, 11)});
    // An empty answer does nothing.
    f.key(Key::F12);
    svc->definitionReplies[1](std::vector<Location>{});
    CHECK(reported.size() == 1);
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(150, 11)});
}

TEST_CASE("go-to-definition's Primary+click follows primary") {
    for (const bool apple : {false, true}) {
        CAPTURE(apple);
        CodeFixture f(definitionText());
        f.ctx.setAppleModifiers(apple);
        auto svc = std::make_shared<HostService>();
        CodeEditor ed(f.te, cpp());
        ed.addService(svc);
        f.caret({150, 0});
        // Cmd+click off Apple, Ctrl+click on Apple: no definition asked.
        f.click(f.at({150, 11}), apple ? wb::Modifiers{.ctrl = true} : wb::Modifiers{.super = true});
        CHECK(svc->definitions.empty());
        f.click(f.at({150, 11}), apple ? wb::Modifiers{.super = true} : wb::Modifiers{.ctrl = true});
        CHECK(svc->definitions.size() == 1);
    }
}

TEST_CASE("Primary+click falls through without a definition service") {
    CodeFixture f(definitionText());
    auto svc = std::make_shared<HostService>();
    svc->featureSet = wb::code::FeatureHover;
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({150, 0});
    f.click(f.at({150, 11}), {.ctrl = true});
    CHECK(f.te.caret().line == 150);
    CHECK(f.te.caret().column >= 11);
    CHECK(svc->definitions.empty());
    // F12 and the menu item are not taken either.
    f.key(Key::F12);
    CHECK(svc->definitions.empty());
    rightClick(f, f.at({150, 11}));
    wb::Menu* menu = f.te.contextMenu();
    REQUIRE(menu);
    CHECK_FALSE(itemNamed(*menu, "Go to Definition"));
    // A service whose features change is asked by its current ones.
    menu->close();
    svc->featureSet = wb::code::FeatureDefinition;
    f.click(f.at({150, 11}), {.ctrl = true});
    CHECK(svc->definitions.size() == 1);
}

// ---- formatting ---------------------------------------------------------------------------------

TEST_CASE("formatting applies the edits as one undo step") {
    const std::string original = "int a=1;\nint  b =2;\nreturn a+b;";
    CodeFixture f(original);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 10});
    f.te.setSelections({{{1, 5}, {1, 6}}, caretAt(2, 10)}, 1);
    const std::size_t steps = f.te.document().undoCount();
    f.key(Key::F, {.shift = true, .alt = true});
    REQUIRE(svc->formats.size() == 1);
    CHECK(svc->formats[0].revision == f.te.document().revision());
    svc->formatReplies[0](std::vector<wb::TextReplace>{
        {{{0, 5}, {0, 6}}, " = "}, {{{1, 3}, {1, 5}}, " "}, {{{2, 8}, {2, 9}}, " + "}});
    CHECK(f.te.text() == "int a = 1;\nint b =2;\nreturn a + b;");
    CHECK(f.te.document().undoCount() == steps + 1);
    CHECK(f.te.selections() == std::vector<TextSelection>{{{1, 4}, {1, 5}}, caretAt(2, 12)});
    CHECK(f.te.primary() == 1);
    CHECK(ed.stats().formatDropped == 0);
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.text() == original);
}

TEST_CASE("a stale or overlapping format reply is dropped") {
    const std::string original = "int a=1;\nint  b =2;\n";
    CodeFixture f(original);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 0});
    CHECK(ed.formatDocument());
    REQUIRE(svc->formats.size() == 1);
    int cancelled = 0;
    svc->formatReplies[0].onStale([&cancelled] { ++cancelled; });
    SUBCASE("stale") {
        f.type("x");
        CHECK(cancelled == 1);
        CHECK(ed.stats().formatDropped == 1);
        svc->formatReplies[0](std::vector<wb::TextReplace>{{{{0, 5}, {0, 6}}, " = "}});
        CHECK(f.te.text() == "int a=1;\nxint  b =2;\n");
    }
    SUBCASE("overlapping") {
        svc->formatReplies[0](std::vector<wb::TextReplace>{{{{0, 3}, {0, 6}}, " a = "}, {{{0, 5}, {0, 6}}, " = "}});
        CHECK(f.te.text() == original);
        CHECK(ed.stats().formatDropped == 1);
        CHECK(cancelled == 0);
    }
    SUBCASE("superseded") {
        CHECK(ed.formatDocument());
        CHECK(cancelled == 1);
        svc->formatReplies[0](std::vector<wb::TextReplace>{{{{0, 5}, {0, 6}}, " = "}});
        CHECK(f.te.text() == original);
        svc->formatReplies[1](std::vector<wb::TextReplace>{{{{0, 5}, {0, 6}}, " = "}});
        CHECK(f.te.text() == "int a = 1;\nint  b =2;\n");
    }
}

TEST_CASE("formatting asks only the highest-priority formatting service") {
    CodeFixture f("int a=1;\n");
    auto low = std::make_shared<HostService>();
    auto high = std::make_shared<HostService>();
    auto none = std::make_shared<HostService>();
    none->featureSet = wb::code::FeatureHover;
    CodeEditor ed(f.te, cpp());
    ed.addService(low, 1);
    ed.addService(high, 5);
    ed.addService(none, 9);
    CHECK(ed.formatDocument());
    CHECK(high->formats.size() == 1);
    CHECK(low->formats.empty());
    CHECK(none->formats.empty());
    f.te.setReadOnly(true);
    CHECK_FALSE(ed.formatDocument());
}

// ---- interplay and lifetime -----------------------------------------------------------------------

TEST_CASE("Escape closes the list, then the hover card, then the signature hint, then the snippet session") {
    CodeFixture f(kCallText);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 4});
    // A snippet session: f(a, b) with its first stop selected.
    REQUIRE(ed.triggerCompletion());
    CompletionItem snippet;
    snippet.label = "f";
    snippet.insertText = "f(${1:a}, ${2:b})";
    snippet.snippet = true;
    svc->completionReplies.back()(CompletionResult{{snippet}, false});
    REQUIRE(ed.completionOpen());
    f.key(Key::Enter);
    REQUIRE(f.te.document().lineText(2) == "    f(a, b)");
    REQUIRE(f.te.selections() == std::vector<TextSelection>{{{2, 6}, {2, 7}}});
    f.type("x");  // over the first stop: the session goes on, and completion asks
    REQUIRE(f.te.document().lineText(2) == "    f(x, b)");
    const std::size_t typedRequest = svc->completionReplies.size() - 1;
    // The signature hint.
    REQUIRE(ed.triggerSignatureHelp());
    svc->signatureReplies.back()(twoInts(0));
    REQUIRE(ed.signatureOpen());
    // The hover card (on a line the hint above the caret does not cover).
    rest(f, {3, 0});
    REQUIRE(!svc->hoverReplies.empty());
    svc->hoverReplies.back()(hoverText("int f(int a, int b)"));
    REQUIRE(ed.hoverOpen());
    // The completion list.
    svc->completionReplies[typedRequest](CompletionResult{{CompletionItem{.label = "xyz"}}, false});
    REQUIRE(ed.completionOpen());

    f.key(Key::Escape);
    CHECK_FALSE(ed.completionOpen());
    CHECK(ed.hoverOpen());
    CHECK(ed.signatureOpen());
    f.key(Key::Escape);
    CHECK_FALSE(ed.hoverOpen());
    CHECK(ed.signatureOpen());
    f.key(Key::Escape);
    CHECK_FALSE(ed.signatureOpen());
    // The snippet session still runs: Tab goes to the next stop.
    f.key(Key::Tab);
    CHECK(f.te.selections() == std::vector<TextSelection>{{{2, 9}, {2, 10}}});
    f.key(Key::Escape);
    f.key(Key::Tab);  // the session is over: Tab is the TextEdit's (it replaces the selection)
    CHECK(f.te.document().lineText(2) != "    f(x, b)");
}

TEST_CASE("no hover is asked while the completion list is open") {
    CodeFixture f(kCallText);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 4});
    REQUIRE(ed.triggerCompletion());
    svc->completionReplies.back()(CompletionResult{{CompletionItem{.label = "abc"}}, false});
    REQUIRE(ed.completionOpen());
    rest(f, {4, 1});
    CHECK(svc->hovers.empty());
    CHECK_FALSE(ed.hoverOpen());
}

TEST_CASE("a document replacement closes the cards and stales their replies") {
    CodeFixture f(kCallText);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 4});
    rest(f, {0, 4});
    svc->hoverReplies.back()(hoverText("int f"));
    REQUIRE(ed.triggerSignatureHelp());
    svc->signatureReplies.back()(twoInts(0));
    REQUIRE(ed.hoverOpen());
    REQUIRE(ed.signatureOpen());
    REQUIRE(ed.goToDefinition());
    REQUIRE(ed.formatDocument());
    int cancelled = 0;
    svc->definitionReplies.back().onStale([&cancelled] { ++cancelled; });
    svc->formatReplies.back().onStale([&cancelled] { ++cancelled; });
    f.te.setText("int g();\n");
    CHECK_FALSE(ed.hoverOpen());
    CHECK_FALSE(ed.signatureOpen());
    CHECK(cancelled == 0);  // the on-stale callbacks run after the call
    f.ctx.update(0);
    CHECK(cancelled == 2);
}

TEST_CASE("destroying the CodeEditor with every popup open removes them") {
    CodeFixture f(kCallText);
    auto svc = std::make_shared<HostService>();
    auto ed = std::make_unique<CodeEditor>(f.te, cpp());
    ed->addService(svc);
    f.caret({2, 4});
    rest(f, {0, 4});
    svc->hoverReplies.back()(hoverText("int f"));
    REQUIRE(ed->triggerSignatureHelp());
    svc->signatureReplies.back()(twoInts(0));
    REQUIRE(ed->triggerCompletion());
    svc->completionReplies.back()(CompletionResult{{CompletionItem{.label = "abc"}}, false});
    REQUIRE(ed->hoverOpen());
    REQUIRE(ed->signatureOpen());
    REQUIRE(ed->completionOpen());
    REQUIRE(ed->goToDefinition());
    int cancelled = 0;
    svc->definitionReplies.back().onStale([&cancelled] { ++cancelled; });
    ed.reset();
    f.ctx.update(0);
    CHECK(cancelled == 1);
    CHECK(popupsTagged(f.win, "code-hover") == 0);
    CHECK(popupsTagged(f.win, "code-signature") == 0);
    CHECK(popupsTagged(f.win, "code-completion") == 0);
    // The TextEdit works on, and the pending replies are no-ops.
    svc->definitionReplies.back()(std::vector<Location>{{kUri, {{0, 4}, {0, 5}}}});
    f.ctx.update(CodeEditor::kHoverCloseSeconds + 0.1);
    f.type("x");
    CHECK(f.te.document().lineText(2) == "    x");
}

TEST_CASE("the TextEdit destroyed with every card open leaves the editor inert") {
    CodeFixture f(kCallText);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 4});
    rest(f, {0, 4});
    svc->hoverReplies.back()(hoverText("int f"));
    REQUIRE(ed.triggerSignatureHelp());
    svc->signatureReplies.back()(twoInts(0));
    f.te.remove();
    f.ctx.update(CodeEditor::kHoverCloseSeconds + 0.1);
    CHECK_FALSE(ed.hoverOpen());
    CHECK_FALSE(ed.signatureOpen());
    CHECK_FALSE(ed.triggerSignatureHelp());
    CHECK_FALSE(ed.goToDefinition());
    CHECK_FALSE(ed.formatDocument());
    CHECK(popupsTagged(f.win, "code-hover") == 0);
    CHECK(popupsTagged(f.win, "code-signature") == 0);
}

TEST_CASE("a handler destroying the editor from definitionRequested is safe") {
    CodeFixture f(definitionText());
    auto svc = std::make_shared<HostService>();
    auto ed = std::make_unique<CodeEditor>(f.te, cpp());
    ed->addService(svc);
    ed->onDefinitionRequested([&ed](const Location&) { ed.reset(); });
    f.caret({150, 11});
    f.key(Key::F12);
    svc->definitionReplies[0](std::vector<Location>{{"file:///b.hpp", {}}});
    CHECK_FALSE(ed);
    f.type("x");
}

TEST_CASE("synchronous answers open the cards in the same event") {
    CodeFixture f(kCallText);
    auto svc = std::make_shared<HostService>();
    svc->synchronous = true;
    svc->syncSignature = twoInts(0);
    svc->syncFormat = {{{{0, 0}, {0, 0}}, "// x\n"}};
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 4});
    f.type("f");
    f.type("(");
    CHECK(ed.signatureOpen() == (svc->signatures.size() == 1));
    f.ctx.update(0);
    CHECK(ed.signatureOpen());
    f.key(Key::F, {.shift = true, .alt = true});
    CHECK(f.te.document().lineText(0) == "// x");
    CHECK(ed.stats().formatDropped == 0);
}

// ---- fix round 1 (the Task 10 review) -------------------------------------------------------------

TEST_CASE("an onStale fired by an edit may edit the document") {
    CodeFixture f("int a=1;\nint b;\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 0});
    REQUIRE(ed.formatDocument());
    REQUIRE(ed.goToDefinition());
    int ran = 0;
    svc->formatReplies[0].onStale([&] {
        ++ran;
        f.te.applyEdits({{{{0, 0}, {0, 0}}, "// "}});
    });
    svc->definitionReplies[0].onStale([&] {
        ++ran;
        f.te.document().replace({{0, 0}, {0, 0}}, "/");
    });
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"x"});
    CHECK_NOTHROW(f.ctx.update(0));
    CHECK(ran == 2);
    CHECK(f.te.document().lineText(0) == "/// int a=1;");
    CHECK(f.te.document().lineText(1) == "xint b;");
}

TEST_CASE("an onStale exception does not hide the change from later listeners") {
    CodeFixture f("int a=1;\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    int seen = 0;
    wb::ScopedConnection later = f.te.document().changed.connect([&seen](const wb::TextChange&) { ++seen; });
    f.caret({0, 0});
    REQUIRE(ed.formatDocument());
    svc->formatReplies[0].onStale([] { throw std::runtime_error("cancel failed"); });
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"x"});
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK(seen == 1);
    CHECK(f.te.document().lineText(0) == "xint a=1;");
    // The editor goes on.
    f.ctx.update(0);
    CHECK(ed.formatDocument());
}

TEST_CASE("diagnosticsChanged for a publish seen during an edit runs after the edit call") {
    CodeFixture f("int a;\nint b;\n");
    CodeEditor* edp = nullptr;
    auto svc = std::make_shared<HostService>();
    wb::ScopedConnection conn = f.te.document().changed.connect([&](const wb::TextChange&) {
        if (edp && f.te.document().lineText(0) == "xint a;")
            svc->publish({Diagnostic{{{1, 4}, {1, 5}}, Severity::Warning, "lint", {}, {}}});
    });
    CodeEditor ed(f.te, cpp());
    edp = &ed;
    ed.addService(svc);
    int changed = 0;
    ed.onDiagnosticsChanged([&] {
        ++changed;
        f.te.document().replace({{1, 0}, {1, 0}}, "/");  // edits: only outside the change signal
    });
    f.te.document().replace({{0, 0}, {0, 0}}, "x");
    CHECK(changed == 0);  // posted
    REQUIRE(ed.diagnostics().size() == 1);
    CHECK_NOTHROW(f.ctx.update(0));
    CHECK(changed == 1);
    CHECK(f.te.document().lineText(1) == "/int b;");
}

TEST_CASE("moving within the hovered word keeps the card") {
    CodeFixture f("int value = 1;\nint other = value;\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 0});
    rest(f, {0, 4});
    REQUIRE(svc->hovers.size() == 1);
    SUBCASE("with the answer's range") {
        HoverInfo h = hoverText("int value");
        h.range = TextRange{{0, 4}, {0, 9}};
        svc->hoverReplies[0](h);
    }
    SUBCASE("without one: the word") { svc->hoverReplies[0](hoverText("int value")); }
    REQUIRE(ed.hoverOpen());
    f.move(f.at({0, 7}));
    f.ctx.update(CodeEditor::kHoverCloseSeconds + 0.05);
    CHECK(ed.hoverOpen());
    f.ctx.update(wb::TextEdit::kHoverSeconds - CodeEditor::kHoverCloseSeconds);  // the rest comes
    CHECK(ed.hoverOpen());
    CHECK(svc->hovers.size() == 1);  // a rest inside the range asks nothing
    f.ctx.update(1);
    CHECK(ed.hoverOpen());
    // A rest outside it is a new hover (right of the card, which lies over line 1).
    f.move(f.at({1, 15}));
    f.ctx.update(wb::TextEdit::kHoverSeconds + 0.1);
    CHECK(svc->hovers.size() == 2);
    // A hover that ended over the text with no rest after it closes.
    svc->hoverReplies[1](hoverText("int other"));
    REQUIRE(ed.hoverOpen());
    f.move({590, 300});
    f.ctx.update(wb::TextEdit::kHoverSeconds + CodeEditor::kHoverCloseSeconds + 0.1);
    CHECK_FALSE(ed.hoverOpen());
}

TEST_CASE("the hover card closes at once on scroll") {
    std::string text;
    for (int i = 0; i < 200; ++i) text += "int v" + std::to_string(i) + " = 1;\n";
    CodeFixture f(text);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({0, 0});
    rest(f, {3, 4});
    svc->hoverReplies[0](hoverText("int v3"));
    REQUIRE(ed.hoverOpen());
    f.te.setScrollOffset({0, 20});
    f.ctx.update(0);
    CHECK_FALSE(ed.hoverOpen());
}

TEST_CASE("long hover content scrolls within a capped card") {
    CodeFixture f(kHoverText);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({0, 0});
    rest(f, {1, 4});
    std::string many;
    for (int i = 0; i < 400; ++i) many += "line " + std::to_string(i) + "\n";
    svc->hoverReplies[0](hoverText(many));
    f.ctx.update(0);
    wb::Popup* card = popupTagged(f.win, "code-hover");
    REQUIRE(card);
    REQUIRE(card->isOpen());
    CHECK(card->bounds().h <= CodeEditor::kCardMaxHeight);
    wb::ScrollArea* area = nullptr;
    for (const auto& c : card->children())
        if (auto* s = dynamic_cast<wb::ScrollArea*>(c.get())) area = s;
    REQUIRE(area);
    CHECK(area->contentSize().h > area->viewportSize().h);
    area->setScrollOffset({0, 1e6f});
    f.ctx.update(0);
    CHECK(area->scrollOffset().y > 0);
    CHECK(ed.hoverOpen());
}

TEST_CASE("a long signature keeps every part at its full width") {
    CodeFixture f(kCallText);
    auto svc = signatureService();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 4});
    REQUIRE(ed.triggerSignatureHelp());
    SignatureHelpInfo h;
    SignatureInfo s;
    s.label = "f(";
    std::vector<std::pair<std::size_t, std::size_t>> params;
    while (s.label.size() < 110) {
        const std::size_t b = s.label.size();
        s.label += "int parameter" + std::to_string(params.size());
        params.emplace_back(b, s.label.size());
        s.label += ", ";
    }
    s.label += "int last)";
    REQUIRE(s.label.size() >= 120);
    for (const auto& [b, e] : params) s.parameters.push_back(ParameterInfo{b, e, {}});
    h.signatures.push_back(s);
    h.activeParameter = 3;
    svc->signatureReplies[0](h);
    f.ctx.update(0);
    wb::Popup* hint = popupTagged(f.win, "code-signature");
    REQUIRE(hint);
    REQUIRE(hint->isOpen());
    CHECK(hint->bounds().x >= 0);
    CHECK(hint->bounds().x + hint->bounds().w <= 600.5f);
    std::vector<wb::Label*> labels;
    collectLabels(*hint, labels);
    std::string joined;
    for (wb::Label* l : labels) {
        if (!l->visible()) continue;
        if (l->tag() != "code-signature-doc") joined += l->text();
        const wb::Rect b = l->bounds();
        const wb::Size need = l->measure({b.w, 1e6f});
        CAPTURE(l->text());
        CHECK(b.h + 0.01f >= need.h);  // every line of it is shown
        if (l->tag() == "active-parameter") CHECK(b.w + 0.01f >= l->measure({1e6f, 1e6f}).w);
    }
    CHECK(joined == s.label);
}

TEST_CASE("signature help asks again when the caret crosses a comma or leaves the call") {
    CodeFixture f(kCallText);
    auto svc = signatureService();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 4});
    f.type("f");
    f.type("(");
    f.type("1");
    f.type(",");
    f.type("2");
    svc->signatureReplies.back()(twoInts(1));
    REQUIRE(ed.signatureOpen());
    const std::size_t asked = svc->signatures.size();
    f.key(Key::Left);  // over '2': no request
    CHECK(svc->signatures.size() == asked);
    f.key(Key::Left);  // over ','
    REQUIRE(svc->signatures.size() == asked + 1);
    svc->signatureReplies.back()(twoInts(0));
    CHECK(signatureRow(f.win)[1]->text() == "int a");
    f.key(Key::Home);  // out of the call
    REQUIRE(svc->signatures.size() == asked + 2);
    svc->signatureReplies.back()(std::nullopt);
    CHECK_FALSE(ed.signatureOpen());
}

TEST_CASE("signature help survives Enter inside a multi-line call") {
    CodeFixture f(kCallText);
    auto svc = signatureService();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 4});
    f.type("f");
    f.type("(");
    f.type("1");
    f.type(",");
    svc->signatureReplies.back()(twoInts(1));
    REQUIRE(ed.signatureOpen());
    const std::size_t asked = svc->signatures.size();
    f.key(Key::Enter);
    CHECK(f.te.caret().line == 3);
    REQUIRE(svc->signatures.size() == asked + 1);
    svc->signatureReplies.back()(twoInts(1));
    CHECK(ed.signatureOpen());
    f.type("2");
    CHECK(svc->signatures.size() == asked + 2);
}

TEST_CASE("a format reply is applied as minimal edits") {
    std::string text;
    for (int i = 0; i < 20; ++i) text += "int v" + std::to_string(i) + "=1;\n";
    CodeFixture f(text);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({15, 3});
    int changes = 0;
    wb::ScopedConnection conn = f.te.document().changed.connect([&changes](const wb::TextChange&) { ++changes; });
    SUBCASE("one whole-document replacement") {
        REQUIRE(ed.formatDocument());
        std::string formatted = text;
        formatted.replace(formatted.find("int v2=1;"), 9, "int v2 = 1;");
        svc->formatReplies[0](std::vector<wb::TextReplace>{{{{0, 0}, f.te.document().endPosition()}, formatted}});
        CHECK(f.te.text() == formatted);
        CHECK(f.te.caret() == TextPosition{15, 3});  // the caret keeps its place
        CHECK(changes == 1);
        f.key(Key::Z, {.ctrl = true});
        CHECK(f.te.text() == text);
    }
    SUBCASE("more than 1000 edits become one replacement") {
        REQUIRE(ed.formatDocument());
        f.ctx.update(1);  // the highlighter idles out
        ed.highlighter()->resetStats();
        std::vector<wb::TextReplace> edits;
        for (std::size_t i = 0; i < 1500; ++i) edits.push_back({{{2, 0}, {2, 0}}, i == 0 ? "/" : ""});
        edits.push_back({{{3, 0}, {3, 0}}, "/"});
        svc->formatReplies[0](edits);
        CHECK(f.te.document().lineText(2) == "/int v2=1;");
        CHECK(f.te.document().lineText(3) == "/int v3=1;");
        CHECK(changes == 1);
        CHECK(f.te.caret() == TextPosition{15, 3});
        CAPTURE(ed.highlighter()->stats().linesLexed);
        CHECK(ed.highlighter()->stats().linesLexed <= 2 + 1);
        f.key(Key::Z, {.ctrl = true});
        CHECK(f.te.text() == text);
    }
    SUBCASE("an edit that changes nothing is dropped") {
        REQUIRE(ed.formatDocument());
        svc->formatReplies[0](std::vector<wb::TextReplace>{{{{0, 0}, f.te.document().endPosition()}, text}});
        CHECK(changes == 0);
        CHECK(f.te.text() == text);
    }
}

TEST_CASE("Primary+click past a line's end asks for no definition") {
    CodeFixture f("int target\nint other;\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 0});
    const wb::Rect end = *f.te.rectAt({0, 10});
    f.click({end.x + 100, end.y + end.h / 2}, {.ctrl = true});
    CHECK(svc->definitions.empty());
    CHECK(f.te.caret() == TextPosition{0, 10});
    f.click(f.at({0, 6}), {.ctrl = true});
    CHECK(svc->definitions.size() == 1);
}

TEST_CASE("every definition location reaches the host, this document's first") {
    CodeFixture f(definitionText());
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    std::vector<Location> found;
    ed.onDefinitionsFound([&found](const std::vector<Location>& ls) { found = ls; });
    f.caret({150, 11});
    f.key(Key::F12);
    const Location a{"file:///b.hpp", {{1, 0}, {1, 1}}}, here{kUri, kDef}, c{"file:///c.hpp", {{2, 0}, {2, 1}}};
    svc->definitionReplies[0](std::vector<Location>{a, here, c});
    REQUIRE(found.size() == 3);
    CHECK(found[0].uri == kUri);
    CHECK(found[1].uri == a.uri);
    CHECK(found[2].uri == c.uri);
    CHECK(f.te.selections() == std::vector<TextSelection>{{kDef.start, kDef.end}});
}

namespace {

// Drops '(' without editing (a host plug-in under the editor's).
struct DropParen final : wb::TextEditPlugin {
    bool textInput(wb::TextEdit&, std::string_view t) override { return t == "("; }
};

}  // namespace

TEST_CASE("typed text is forgotten when its event ends") {
    CodeFixture f(kCallText);
    auto svc = signatureService();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.te.addPlugin(std::make_shared<DropParen>(), 60);  // under the editor's, over pairing
    f.caret({2, 4});
    f.type("(");  // dropped: nothing edited
    CHECK(f.te.document().lineText(2) == "    ");
    // A later edit made as input by code is not typing.
    f.te.runAsInputEvent([&] { f.te.insertText("f"); });
    CHECK(f.te.document().lineText(2) == "    f");
    CHECK(svc->signatures.empty());
}

TEST_CASE("the hover card closes soon after the pointer leaves its range") {
    CodeFixture f("int value = 1;\nint other = value;\nint third = other;\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 0});
    rest(f, {0, 4});
    REQUIRE(svc->hovers.size() == 1);
    HoverInfo h = hoverText("int value");
    h.range = TextRange{{0, 4}, {0, 9}};
    svc->hoverReplies[0](h);
    REQUIRE(ed.hoverOpen());
    SUBCASE("moving out of the range over the text") {
        f.move(f.at({0, 12}));  // the same line, past the range
        f.ctx.update(0.05);
        f.move(f.at({0, 13}));  // moving on does not put the close off
        f.ctx.update(CodeEditor::kHoverCloseSeconds - 0.05 + 0.02);
        CHECK_FALSE(ed.hoverOpen());
        CHECK(svc->hovers.size() == 1);
    }
    SUBCASE("moving within the range keeps it until a rest") {
        f.move(f.at({0, 6}));
        f.ctx.update(0.2);
        f.move(f.at({0, 7}));
        f.ctx.update(0.2);
        f.move(f.at({0, 8}));
        f.ctx.update(CodeEditor::kHoverCloseSeconds + 0.1);
        CHECK(ed.hoverOpen());
        f.ctx.update(0.15);  // the rest comes, inside the range
        CHECK(ed.hoverOpen());
        f.ctx.update(1);
        CHECK(ed.hoverOpen());
        CHECK(svc->hovers.size() == 1);
    }
    SUBCASE("moving out and onto the card in time keeps it") {
        f.move(f.at({0, 12}));
        f.ctx.update(0.05);
        wb::Popup* card = popupTagged(f.win, "code-hover");
        REQUIRE(card);
        f.move(card->bounds().center());
        f.ctx.update(1);
        CHECK(ed.hoverOpen());
    }
}

TEST_CASE("a definition in this document given in UTF-16 columns is converted to bytes") {
    CodeFixture f("int caf\xC3\xA9 = 1; int z = 0;\nint w = z;\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    std::vector<Location> found;
    ed.onDefinitionsFound([&found](const std::vector<Location>& ls) { found = ls; });
    std::vector<Location> requested;
    ed.onDefinitionRequested([&requested](const Location& l) { requested.push_back(l); });
    f.caret({1, 8});
    REQUIRE(ed.goToDefinition());
    CHECK(Location{}.columns == wb::code::ColumnUnits::Utf8Bytes);  // the default
    // 'z' is UTF-16 column 18, byte column 19 (the e-acute is two bytes).
    const TextRange other{{3, 2}, {3, 4}};
    svc->definitionReplies[0](std::vector<Location>{{"file:///b.cpp", other, wb::code::ColumnUnits::Utf16},
                                                    {kUri, {{0, 18}, {0, 19}}, wb::code::ColumnUnits::Utf16}});
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 19}, {0, 20}}});
    REQUIRE(found.size() == 2);
    CHECK(found[0].uri == kUri);
    CHECK(found[0].range == TextRange{{0, 19}, {0, 20}});
    CHECK(found[0].columns == wb::code::ColumnUnits::Utf8Bytes);
    // Another document's location reaches the host as the service gave it.
    CHECK(found[1].range == other);
    CHECK(found[1].columns == wb::code::ColumnUnits::Utf16);
    CHECK(requested.empty());
}

// ---- 2f-2 Task 6 (P2): a superseded reply's on-stale callback that edits ------------------------

namespace {

// A host service whose requests must be at the document's revision now and inside the document.
class CurrentRevisionService : public HostService {
public:
    static void checkCurrent(const wb::code::Request& r) {
        REQUIRE(r.doc);
        CHECK(r.revision == r.doc->document->revision());
        CHECK(r.doc->document->clamp(r.position) == r.position);
    }
    void hover(const wb::code::Request& r, wb::code::Reply<std::optional<HoverInfo>> reply) override {
        checkCurrent(r);
        HostService::hover(r, std::move(reply));
    }
    void signatureHelp(const wb::code::Request& r, wb::code::Reply<std::optional<SignatureHelpInfo>> reply) override {
        checkCurrent(r);
        HostService::signatureHelp(r, std::move(reply));
    }
};

}  // namespace

TEST_CASE("an editing onStale makes the next request at the document's revision") {
    CodeFixture f(kCallText);
    auto svc = std::make_shared<CurrentRevisionService>();
    svc->featureSet = wb::code::FeatureSignatureHelp;
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 4});
    f.type("f");
    f.type("(");
    REQUIRE(svc->signatures.size() == 1);
    int edits = 0;
    svc->signatureReplies[0].onStale([&] {
        ++edits;
        f.te.document().replace({{2, 0}, {2, 0}}, "  ");  // before the caret, on its line
    });
    f.type("1");  // asks again: the pending reply is superseded and its callback edits first
    CHECK(edits == 1);
    CHECK(f.te.document().lineText(2) == "      f(1)");  // pairing closed the call
    CHECK(f.te.caret() == TextPosition{2, 9});
    // Every request after the edit (the caret's move across '(' asks again too) is at the
    // document's revision and the primary caret (CurrentRevisionService checks each one).
    REQUIRE(svc->signatures.size() >= 2);
    for (std::size_t i = 1; i < svc->signatures.size(); ++i) {
        CHECK(svc->signatures[i].revision == f.te.document().revision());
        CHECK(svc->signatures[i].position == f.te.caret());
    }
    svc->signatureReplies.back()(twoInts(0));
    CHECK(ed.signatureOpen());
}

TEST_CASE("an editing onStale ends a hover round") {
    // The first service's hover request re-enters the editor and asks for a definition, which
    // supersedes its pending definition reply; that reply's on-stale callback edits the
    // document. The second service would get a hover request older than the document: the round
    // ends instead. (The round's own superseded hover replies are flushed when the previous hover
    // ends, before any new rest.)
    struct Reentrant final : CurrentRevisionService {
        CodeEditor* editor = nullptr;
        void hover(const wb::code::Request& r, wb::code::Reply<std::optional<HoverInfo>> reply) override {
            CurrentRevisionService::hover(r, std::move(reply));
            editor->goToDefinition();
        }
    };
    CodeFixture f(kHoverText);
    auto first = std::make_shared<Reentrant>();
    auto second = std::make_shared<CurrentRevisionService>();
    CodeEditor ed(f.te, cpp());
    first->editor = &ed;
    ed.addService(first, 5);
    ed.addService(second, 1);
    f.caret({0, 0});
    REQUIRE(ed.goToDefinition());
    REQUIRE(first->definitionReplies.size() == 1);
    int edits = 0;
    first->definitionReplies[0].onStale([&] {
        ++edits;
        f.te.document().replace({{2, 0}, {2, 0}}, "/");
    });
    rest(f, {1, 8});
    CHECK(edits == 1);
    CHECK(f.te.document().lineText(2) == "/int z = y;");
    REQUIRE(first->hovers.size() == 1);
    // The round ended before the second service: it got no request at an older revision.
    CHECK(second->hovers.empty());
    CHECK(first->hoverReplies[0].stale());
    CHECK_FALSE(ed.hoverOpen());
}

// A theme that puts an exit on every widget: the cards' own hides and removals skip it.
TEST_CASE("the code cards' own hides and removals skip a theme's exits") {
    CodeFixture f(kCallText);
    auto out = std::make_shared<wb::Animation>();
    out->name = "out";
    out->tracks = {{.property = wb::AnimProperty::Opacity, .duration = 0.5f,
                    .keys = {wb::AnimationKey{.at = 0, .value = 1}, wb::AnimationKey{.at = 1, .value = 0}}}};
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({""}, {.onDisappear = out});
    f.ctx.setTheme(theme);
    auto svc = signatureService();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({2, 4});
    f.type("f");
    f.type("(");
    SignatureHelpInfo documented = twoInts(0);
    documented.signatures[0].documentation = "Adds.";
    svc->signatureReplies[0](documented);
    REQUIRE(ed.signatureOpen());
    f.ctx.update(0);
    f.type("1");
    svc->signatureReplies[1](twoInts(0));  // no documentation: its label hides
    f.ctx.update(0);
    auto exiting = [&](auto& self, const wb::Widget& w) -> std::size_t {
        std::size_t n = w.exiting() ? 1 : 0;
        for (const auto& c : w.children()) n += self(self, *c);
        return n;
    };
    CHECK(exiting(exiting, f.win.overlay()) == 0);
    f.key(Key::Escape);
    f.ctx.update(0);
    CHECK_FALSE(ed.signatureOpen());
    CHECK(exiting(exiting, f.win.overlay()) + exiting(exiting, f.win.root()) == 0);
}
