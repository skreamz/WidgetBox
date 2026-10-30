#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "code_fixture.hpp"
#include "test_support.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/widgets.hpp"

// CodeEditor's completion: requests (typing, trigger characters, Primary+Space, incomplete
// answers), staleness, merging, scoring, the list's keys and the every-caret accept.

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
using wb::code::TriggerKind;
using wb::code::test::CodeFixture;
using wb::code::test::HostService;

CodeOptions cpp() {
    CodeOptions o;
    o.uri = "file:///a.cpp";
    o.lexer = cppLexer();
    return o;
}

CompletionResult result(std::initializer_list<const char*> labels, bool incomplete = false) {
    CompletionResult r;
    for (const char* l : labels) r.items.push_back(CompletionItem{.label = l});
    r.incomplete = incomplete;
    return r;
}

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

// The completion popup in the window's overlay (null when there is none).
wb::Popup* completionPopup(wb::Window& w) {
    for (const auto& c : w.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->tag() == "code-completion") return p;
    return nullptr;
}

std::size_t completionPopups(wb::Window& w) {
    std::size_t n = 0;
    for (const auto& c : w.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->tag() == "code-completion") ++n;
    return n;
}

wb::ListView* completionList(wb::Window& w) {
    wb::Popup* p = completionPopup(w);
    REQUIRE(p);
    for (const auto& c : p->children())
        if (auto* l = dynamic_cast<wb::ListView*>(c.get())) return l;
    return nullptr;
}

wb::Label* completionDetail(wb::Window& w) {
    wb::Popup* p = completionPopup(w);
    REQUIRE(p);
    for (const auto& c : p->children())
        if (auto* l = dynamic_cast<wb::Label*>(c.get()); l && l->tag() == "code-completion-detail") return l;
    return nullptr;
}

using Labels = std::vector<std::string>;

// "int f() {", an indented blank line per extra caret line, "}".
constexpr const char* kBody = "int f() {\n    \n    \n}\n";

}  // namespace

TEST_CASE("typing an identifier asks once and filters locally") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("r");
    REQUIRE(svc->completions.size() == 1);
    CHECK(svc->completions[0].trigger == TriggerKind::Invoked);
    CHECK(svc->completions[0].triggerCharacter.empty());
    CHECK(svc->completions[0].position == TextPosition{1, 5});
    CHECK(svc->completions[0].revision == f.te.document().revision());
    CHECK_FALSE(ed.completionOpen());  // nothing to show yet
    svc->completionReplies[0](result({"return", "result", "repeat", "xr"}));
    REQUIRE(ed.completionOpen());
    // Three prefix matches by label; "xr" has no "r" at a word start (Task 8 review).
    CHECK(ed.completionLabels() == Labels{"repeat", "result", "return"});
    f.ctx.update(0);
    const wb::Rect word = *f.te.rectAt({1, 4});
    wb::Popup* popup = completionPopup(f.win);
    REQUIRE(popup);
    CHECK(popup->bounds().x == doctest::Approx(word.x));
    CHECK(popup->bounds().y == doctest::Approx(word.y + word.h + popup->gap()));
    CHECK(popup->bounds().w >= 240);
    CHECK(f.te.hasFocus());
    f.type("e");
    f.type("s");
    CHECK(svc->completions.size() == 1);
    CHECK(ed.completionLabels() == Labels{"result"});
    CHECK(f.te.document().lineText(1) == "    res");
    CHECK(ed.stats().requests == 1);
}

TEST_CASE("a trigger character asks with its character") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    auto other = std::make_shared<HostService>();  // no triggers: not asked for "."
    svc->triggers = ".";
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    ed.addService(other);
    f.caret({1, 4});
    f.type("a");
    REQUIRE(svc->completions.size() == 1);
    REQUIRE(other->completions.size() == 1);
    f.type(".");
    REQUIRE(svc->completions.size() == 2);
    CHECK(other->completions.size() == 1);
    CHECK(svc->completions[1].trigger == TriggerKind::Character);
    CHECK(svc->completions[1].triggerCharacter == ".");
    CHECK(svc->completions[1].position == TextPosition{1, 6});
    CHECK(svc->completionReplies[0].stale());
    CHECK(other->completionReplies[0].stale());  // the word ended: its session too
    svc->completionReplies[1](result({"size", "push"}));
    REQUIRE(ed.completionOpen());
    CHECK(ed.completionLabels() == Labels{"push", "size"});  // an empty prefix: all of them
    f.ctx.update(0);
    CHECK(completionPopup(f.win)->bounds().x == doctest::Approx(f.te.rectAt({1, 6})->x));
    // Typing filters the trigger's answer locally.
    f.type("s");
    CHECK(svc->completions.size() == 2);
    CHECK(ed.completionLabels() == Labels{"size"});  // "push" has no "s" at a word start
}

TEST_CASE("Primary+Space opens on an empty prefix") {
    CodeFixture f("int f() {\n    x \n}\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 6});
    f.key(Key::Space, {.ctrl = true});
    REQUIRE(svc->completions.size() == 1);
    CHECK(svc->completions[0].trigger == TriggerKind::Invoked);
    CHECK(svc->completions[0].position == TextPosition{1, 6});
    CHECK(f.te.document().lineText(1) == "    x ");  // the key typed nothing
    svc->completionReplies[0](result({"b", "a"}));
    REQUIRE(ed.completionOpen());
    CHECK(ed.completionLabels() == Labels{"a", "b"});
    f.ctx.update(0);
    CHECK(completionPopup(f.win)->bounds().x == doctest::Approx(f.te.rectAt({1, 6})->x));
    // Inside a word it completes that word: the request is at the caret, the list at its start.
    f.key(Key::Escape);
    f.caret({1, 5});
    CHECK(ed.triggerCompletion());
    svc->completionReplies[1](result({"xy", "b"}));
    CHECK(ed.completionLabels() == Labels{"xy"});
    // No service offering completion: the key is left to the host.
    svc->featureSet = 0;
    CHECK_FALSE(ed.triggerCompletion());
}

TEST_CASE("a late answer is filtered by the current prefix") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("r");
    f.type("e");
    REQUIRE(svc->completions.size() == 1);
    svc->completionReplies[0](result({"repeat", "result", "xr"}));
    CHECK(ed.completionLabels() == Labels{"repeat", "result"});
}

TEST_CASE("a late answer's ranges are ignored after more typing") {
    // P11: an item's range and additional edits are in the request's revision; after more typing
    // the range is the identifier before the caret and the additional edits are dropped.
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("r");
    f.type("e");
    CompletionResult r;
    r.items.push_back(CompletionItem{.label = "result",
                                     .range = TextRange{{1, 4}, {1, 5}},
                                     .additionalEdits = {{{{0, 0}, {0, 0}}, "// x\n"}}});
    svc->completionReplies[0](std::move(r));
    REQUIRE(ed.completionOpen());
    f.key(Key::Enter);
    CHECK(f.te.text() == "int f() {\n    result\n    \n}\n");
    CHECK(f.te.caret() == TextPosition{1, 10});
}

TEST_CASE("an answer for an older word start is stale") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("r");
    REQUIRE(svc->completionReplies.size() == 1);
    int cancelled = 0;
    svc->completionReplies[0].onStale([&cancelled] { ++cancelled; });
    SUBCASE("moved by a key: stale at once, its on-stale callback called") {
        f.key(Key::Down);
        CHECK(f.te.caret().line == 2);
        CHECK(ed.stats().staleReplies == 1);
        CHECK(cancelled == 1);
        CHECK(svc->completionReplies[0].stale());
        svc->completionReplies[0](result({"result"}));
        CHECK_FALSE(ed.completionOpen());
        CHECK(ed.stats().staleReplies == 1);
    }
    SUBCASE("moved by code: the answer finds the caret gone and is dropped as stale") {
        f.te.setSelection(caretAt(2, 4));
        svc->completionReplies[0](result({"result"}));
        CHECK_FALSE(ed.completionOpen());
        CHECK(ed.stats().staleReplies == 1);
        // The session ended: typing in the old word asks again.
        f.caret({1, 5});
        f.type("e");
        CHECK(svc->completions.size() == 2);
    }
    SUBCASE("Escape before the answer") {
        f.key(Key::Escape);
        CHECK(cancelled == 1);
        CHECK(ed.stats().staleReplies == 1);
    }
    SUBCASE("a word ended by a non-identifier character") {
        f.type(" ");
        CHECK(cancelled == 1);
        CHECK(svc->completions.size() == 1);
    }
}

TEST_CASE("a synchronous reply opens the list in the same event") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    svc->synchronous = true;
    svc->syncCompletion = result({"return", "result"});
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"r"});
    f.ctx.update(0);  // one event
    CHECK(ed.completionOpen());
    CHECK(ed.completionLabels() == Labels{"result", "return"});
    CHECK(ed.stats().staleReplies == 0);
    // From the command too, by code.
    f.key(Key::Escape);
    CHECK_FALSE(ed.completionOpen());
    CHECK(ed.triggerCompletion());
    CHECK(ed.completionOpen());
}

TEST_CASE("an incomplete result asks again on the next keystroke") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    auto complete = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc, 1);
    ed.addService(complete);
    f.caret({1, 4});
    f.type("r");
    REQUIRE(svc->completions.size() == 1);
    svc->completionReplies[0](result({"ra", "rab", "rb"}, true));
    complete->completionReplies[0](result({"rac"}));
    CHECK(ed.completionLabels() == Labels{"ra", "rab", "rac", "rb"});
    f.type("a");
    REQUIRE(svc->completions.size() == 2);
    CHECK(complete->completions.size() == 1);  // its answer was complete
    CHECK(svc->completions[1].trigger == TriggerKind::Incomplete);
    CHECK(svc->completions[1].position == TextPosition{1, 6});
    // Meanwhile the old answer is filtered.
    CHECK(ed.completionLabels() == Labels{"ra", "rab", "rac"});
    svc->completionReplies[1](result({"rad", "rab"}));
    CHECK(ed.completionLabels() == Labels{"rab", "rac", "rad"});
    f.type("b");
    CHECK(svc->completions.size() == 2);  // complete now
    CHECK(ed.completionLabels() == Labels{"rab"});
}

TEST_CASE("keys move the highlight and Enter accepts at every caret as one undo step") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.te.setSelections({caretAt(1, 4), caretAt(2, 4)}, 0);
    f.type("r");
    f.type("e");
    svc->completionReplies[0](result({"repeat", "result", "return"}));
    REQUIRE(ed.completionOpen());
    wb::ListView* list = completionList(f.win);
    REQUIRE(list);
    CHECK(list->currentIndex() == 0);
    f.key(Key::Down);
    CHECK(list->currentIndex() == 1);
    CHECK(f.te.selections().size() == 2);
    CHECK(f.te.caret() == TextPosition{1, 6});
    CHECK(f.te.hasFocus());
    f.key(Key::Enter);
    CHECK_FALSE(ed.completionOpen());
    CHECK(f.te.text() == "int f() {\n    result\n    result\n}\n");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(1, 10), caretAt(2, 10)});
    // The accept joined the typing run: one undo removes the typed "re" and the completion.
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.text() == kBody);
    f.key(Key::Y, {.ctrl = true});
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(1, 10), caretAt(2, 10)});
}

TEST_CASE("Up, Down, PageUp and PageDown clamp and Tab accepts") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("r");
    CompletionResult r;
    for (int i = 0; i < 30; ++i) r.items.push_back({.label = "r" + std::string(1, static_cast<char>('a' + i / 10)) +
                                                              std::string(1, static_cast<char>('a' + i % 10))});
    svc->completionReplies[0](std::move(r));
    wb::ListView* list = completionList(f.win);
    REQUIRE(list);
    f.key(Key::Up);
    CHECK(list->currentIndex() == 0);
    f.key(Key::PageDown);
    CHECK(list->currentIndex() == CodeEditor::kCompletionRows - 1);
    f.key(Key::PageDown);
    f.key(Key::PageDown);
    f.key(Key::PageDown);
    CHECK(list->currentIndex() == 29);
    f.key(Key::Down);
    CHECK(list->currentIndex() == 29);
    f.key(Key::PageUp);
    CHECK(list->currentIndex() == 29 - (CodeEditor::kCompletionRows - 1));
    f.key(Key::Up);
    CHECK(list->currentIndex() == 28 - (CodeEditor::kCompletionRows - 1));
    CHECK(f.te.caret() == TextPosition{1, 5});
    f.key(Key::Tab);  // accepts; no indent
    CHECK_FALSE(ed.completionOpen());
    CHECK(f.te.document().lineText(1) == "    rbj");
}

TEST_CASE("a row press highlights and a double click accepts") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("r");
    svc->completionReplies[0](result({"repeat", "result", "return"}));
    f.ctx.update(0);
    wb::ListView* list = completionList(f.win);
    REQUIRE(list);
    const wb::Rect b = list->bounds();
    const wb::Vec2 row1{b.x + 20, b.y + list->rowHeight() * 1.5f};
    f.click(row1);
    CHECK(list->currentIndex() == 1);
    CHECK(f.te.hasFocus());
    CHECK(ed.completionOpen());
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, row1, 0, 0, 2, {}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, row1, 0, 0, 0, {}});
    f.ctx.update(0);
    CHECK_FALSE(ed.completionOpen());
    CHECK(f.te.document().lineText(1) == "    result");
    CHECK(f.te.caret() == TextPosition{1, 10});
    CHECK(f.te.hasFocus());
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.text() == kBody);
}

TEST_CASE("an item range and additional edits apply together") {
    CodeFixture f("x\nres\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 3});
    CHECK(ed.triggerCompletion());
    CompletionResult r;
    r.items.push_back(CompletionItem{.label = "result",
                                     .range = TextRange{{1, 0}, {1, 3}},
                                     .additionalEdits = {{{{0, 0}, {0, 0}}, "#include <x>\n"},
                                                         {{{1, 1}, {1, 2}}, "Q"}}});  // overlaps: dropped
    svc->completionReplies[0](std::move(r));
    REQUIRE(ed.completionOpen());
    f.key(Key::Enter);
    CHECK(f.te.text() == "#include <x>\nx\nresult\n");
    CHECK(f.te.caret() == TextPosition{2, 6});
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.text() == "x\nres\n");
}

TEST_CASE("a hundred thousand items are capped and filtering stays bounded") {
    static_assert(CodeEditor::kMaxCompletionItems == 2000);
    static_assert(CodeEditor::kCompletionRows == 10);
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("a");
    CompletionResult r;
    r.items.reserve(100000);
    for (int i = 0; i < 100000; ++i) r.items.push_back({.label = "a" + std::to_string(i)});
    ed.resetStats();
    svc->completionReplies[0](std::move(r));
    CHECK(ed.stats().completionItemsDropped == 98000);
    CHECK(ed.stats().completionItemsScored <= 2000);
    CHECK(ed.completionLabels().size() == 2000);
    for (const char* k : {"1", "2", "3"}) {
        ed.resetStats();
        f.type(k);
        CHECK(ed.stats().completionItemsScored <= 2000);
        CHECK(ed.stats().requests == 0);
    }
    REQUIRE_FALSE(ed.completionLabels().empty());
    CHECK(ed.completionLabels().front() == "a123");
}

TEST_CASE("ranges past the line are clamped") {
    CodeFixture f("ab abcdefghij\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({0, 9});
    CHECK(ed.triggerCompletion());  // the word "abcdef" before the caret, "ghij" after it
    CompletionResult r;
    r.items.push_back(CompletionItem{.label = "Z", .filterText = "abcdefZ", .range = TextRange{{0, 3}, {0, 500}}});
    r.items.push_back(CompletionItem{.label = "Y", .filterText = "abcdefY", .range = TextRange{{7, 3}, {9, 0}}});
    svc->completionReplies[0](std::move(r));
    REQUIRE(ed.completionLabels() == Labels{"Y", "Z"});
    f.key(Key::Down);
    f.key(Key::Enter);
    // Ending at column 500 of a 13-byte line: replaced to the line's end.
    CHECK(f.te.document().lineText(0) == "ab Z");
    CHECK(f.te.caret() == TextPosition{0, 4});
    // Past the document: clamped to its end, which no longer holds the word: the word is replaced.
    CHECK(ed.triggerCompletion());
    r = {};
    r.items.push_back(CompletionItem{.label = "Y", .filterText = "ZY", .range = TextRange{{7, 3}, {9, 0}}});
    svc->completionReplies[1](std::move(r));
    f.key(Key::Enter);
    CHECK(f.te.text() == "ab Y\n");
}

TEST_CASE("two services' items are merged without duplicates") {
    CodeFixture f(kBody);
    auto high = std::make_shared<HostService>();
    auto low = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(low, 0);
    ed.addService(high, 10);
    f.caret({1, 4});
    f.type("r");
    REQUIRE(low->completions.size() == 1);
    REQUIRE(high->completions.size() == 1);
    CompletionResult lr;
    lr.items.push_back({.label = "run", .detail = "low"});
    lr.items.push_back({.label = "rx", .detail = "low rx"});
    lr.items.push_back({.label = "run", .detail = "other text", .insertText = "run()"});
    low->completionReplies[0](std::move(lr));
    CHECK(ed.completionLabels() == Labels{"run", "run", "rx"});
    wb::Label* detail = completionDetail(f.win);
    REQUIRE(detail);
    CHECK(detail->text() == "low");
    CHECK(detail->visible());
    CompletionResult hr;
    hr.items.push_back({.label = "run", .detail = "high"});
    hr.items.push_back({.label = "rz"});
    high->completionReplies[0](std::move(hr));
    CHECK(ed.completionLabels() == Labels{"run", "run", "rx", "rz"});
    CHECK(detail->text() == "high");
    f.key(Key::Down);
    CHECK(detail->text() == "other text");
    f.key(Key::Down);
    f.key(Key::Down);
    CHECK_FALSE(detail->visible());  // rz has no detail
}

TEST_CASE("the list closes on Escape, blur, caret moves and setText, and setText stales the request") {
    CodeFixture f(kBody);
    auto& other = f.win.root().children()[0]->add<wb::Button>("other");
    auto svc = std::make_shared<HostService>();
    auto slow = std::make_shared<HostService>();  // never answers
    CodeEditor ed(f.te, cpp());
    ed.addService(svc, 1);
    ed.addService(slow);
    f.caret({1, 4});
    const auto open = [&] {
        f.type("r");
        REQUIRE(!svc->completionReplies.empty());
        svc->completionReplies.back()(result({"result", "return"}));
        REQUIRE(ed.completionOpen());
    };
    int cancelled = 0;
    const auto watch = [&] { slow->completionReplies.back().onStale([&cancelled] { ++cancelled; }); };
    SUBCASE("Escape") {
        open();
        watch();
        f.key(Key::Escape);
        CHECK_FALSE(ed.completionOpen());
        CHECK(cancelled == 1);
        CHECK(f.te.hasFocus());
        f.type("e");  // the same word: asked again
        CHECK(svc->completions.size() == 2);
    }
    SUBCASE("blur") {
        open();
        watch();
        other.focus();
        f.ctx.update(0);
        CHECK_FALSE(ed.completionOpen());
        CHECK(cancelled == 1);
    }
    SUBCASE("a caret move off the word") {
        open();
        watch();
        f.key(Key::Left);
        CHECK(ed.completionOpen());  // still in the word (at its start)
        f.key(Key::Left);
        CHECK_FALSE(ed.completionOpen());
        CHECK(cancelled == 1);
    }
    SUBCASE("a click elsewhere in the text") {
        open();
        watch();
        f.click(f.at({0, 1}));
        CHECK(f.te.caret().line == 0);
        CHECK_FALSE(ed.completionOpen());
        CHECK(cancelled == 1);
    }
    SUBCASE("a selection") {
        open();
        watch();
        f.key(Key::Left, {.shift = true});
        CHECK_FALSE(ed.completionOpen());
        CHECK(cancelled == 1);
    }
    SUBCASE("setText") {
        open();
        watch();
        const auto staleBefore = ed.stats().staleReplies;
        f.te.setText("int x;\n");
        CHECK_FALSE(ed.completionOpen());
        CHECK(slow->completionReplies.back().stale());
        CHECK(cancelled == 0);  // its on-stale callback runs after the call
        f.ctx.update(0);
        CHECK(cancelled == 1);
        CHECK(ed.stats().staleReplies == staleBefore + 1);
        f.ctx.update(0);
        CHECK_FALSE(ed.completionOpen());
    }
    SUBCASE("setText with the request pending") {
        f.type("r");
        int first = 0;
        svc->completionReplies.back().onStale([&first] { ++first; });
        f.te.setText("int x;\n");
        f.ctx.update(0);
        CHECK(first == 1);
        svc->completionReplies.back()(result({"result"}));
        CHECK_FALSE(ed.completionOpen());
    }
    SUBCASE("Backspace past the word start") {
        open();
        f.key(Key::Backspace);
        CHECK_FALSE(ed.completionOpen());
    }
    SUBCASE("undo") {
        open();
        f.key(Key::Z, {.ctrl = true});
        CHECK_FALSE(ed.completionOpen());
    }
}

TEST_CASE("with the list open Enter and Tab are its own, and pairing still pairs") {
    // The editor's plug-in (100) is above pairing (50) and auto-indent (40).
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    svc->synchronous = true;
    svc->syncCompletion = result({"result"});
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    SUBCASE("Enter accepts instead of auto-indent") {
        f.type("r");
        REQUIRE(ed.completionOpen());
        f.key(Key::Enter);
        CHECK(f.te.text() == "int f() {\n    result\n    \n}\n");
        // Closed, Enter is auto-indent's.
        f.key(Key::Enter);
        CHECK(f.te.document().lineText(2) == "    ");
    }
    SUBCASE("Tab accepts instead of indenting") {
        f.type("r");
        f.key(Key::Tab);
        CHECK(f.te.document().lineText(1) == "    result");
    }
    SUBCASE("an opener closes the list and is still paired") {
        f.type("r");
        REQUIRE(ed.completionOpen());
        f.type("(");
        CHECK_FALSE(ed.completionOpen());
        CHECK(f.te.document().lineText(1) == "    r()");
    }
}

TEST_CASE("removing a service drops its items from the open list") {
    CodeFixture f(kBody);
    auto a = std::make_shared<HostService>();
    auto b = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(a);
    ed.addService(b);
    f.caret({1, 4});
    f.type("r");
    a->completionReplies[0](result({"ra"}));
    b->completionReplies[0](result({"rb"}));
    CHECK(ed.completionLabels() == Labels{"ra", "rb"});
    CHECK(ed.removeService(*a));
    CHECK(ed.completionLabels() == Labels{"rb"});
    CHECK(ed.removeService(*b));
    CHECK_FALSE(ed.completionOpen());
}

TEST_CASE("the window closing with the list open is clean") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    auto slow = std::make_shared<HostService>();
    auto ed = std::make_unique<CodeEditor>(f.te, cpp());
    ed->addService(svc);
    ed->addService(slow);
    f.caret({1, 4});
    f.type("r");
    svc->completionReplies[0](result({"result"}));
    REQUIRE(ed->completionOpen());
    int cancelled = 0;
    slow->completionReplies[0].onStale([&cancelled] { ++cancelled; });
    f.ctx.destroyWindow(f.win);
    f.ctx.update(0);
    CHECK(ed->textEdit() == nullptr);
    CHECK_FALSE(ed->completionOpen());
    CHECK(ed->completionLabels().empty());
    CHECK(cancelled == 1);
    CHECK_FALSE(ed->triggerCompletion());
    slow->completionReplies[0](result({"x"}));  // stale: a no-op
    ed.reset();
}

TEST_CASE("destroying the CodeEditor with the list open removes the popup") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    auto ed = std::make_unique<CodeEditor>(f.te, cpp());
    ed->addService(svc);
    f.caret({1, 4});
    f.type("r");
    svc->completionReplies[0](result({"result"}));
    REQUIRE(ed->completionOpen());
    CHECK(completionPopups(f.win) == 1);
    ed.reset();
    f.ctx.update(0);
    CHECK(completionPopups(f.win) == 0);
    f.type("e");
    f.key(Key::Enter);
    CHECK(f.te.document().lineText(1) == "    re");
    // A TextEdit removed with the list open: the popup goes with it, the editor goes inert.
    auto ed2 = std::make_unique<CodeEditor>(f.te, cpp());
    ed2->addService(svc);
    f.caret({1, 6});
    CHECK(ed2->triggerCompletion());
    svc->completionReplies.back()(result({"result"}));
    REQUIRE(ed2->completionOpen());
    f.te.remove();
    f.ctx.update(0);
    CHECK(ed2->textEdit() == nullptr);
    CHECK_FALSE(ed2->completionOpen());
    CHECK(completionPopups(f.win) == 0);
    ed2.reset();
}

namespace {
// MonoTestFont counting the calls that do work: shape (a TextCache miss), measure and caretStops.
struct CountingFont : wb::MonoTestFont {
    std::uint64_t shapes = 0, measures = 0, stops = 0;
    wb::Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                     const wb::TextOptions& opts) override {
        ++measures;
        return MonoTestFont::measure(utf8, family, size, scale, opts);
    }
    wb::GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                       const wb::TextOptions& opts) override {
        ++shapes;
        return MonoTestFont::shape(utf8, family, size, scale, opts);
    }
    std::vector<wb::CaretStop> caretStops(std::string_view utf8, std::string_view family, float size,
                                          float scale) override {
        ++stops;
        return MonoTestFont::caretStops(utf8, family, size, scale);
    }
    std::uint64_t calls() const { return shapes + measures + stops; }
    void reset() { shapes = measures = stops = 0; }
};
}  // namespace

TEST_CASE("typing with the list open and narrowing stays bounded") {
    std::string text;
    for (int i = 0; i < 2000; ++i) text += "int v" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
    CodeFixture f(text);
    auto counting = std::make_unique<CountingFont>();
    CountingFont* font = counting.get();
    f.ctx.setFontProvider(std::move(counting));
    auto svc = std::make_shared<HostService>();
    svc->synchronous = true;
    // 2000 items: "qz", "qqz", ... (130 q's then z), so each typed q narrows the list by one, and
    // 1870 that never match.
    for (std::size_t n = 1; n <= 130; ++n) svc->syncCompletion.items.push_back({.label = std::string(n, 'q') + "z"});
    for (int i = 0; svc->syncCompletion.items.size() < 2000; ++i)
        svc->syncCompletion.items.push_back({.label = "w" + std::to_string(i)});
    auto never = std::make_shared<HostService>();  // never answers
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    ed.addService(never);
    const std::size_t line = 1000;
    const TextPosition at{line, f.te.document().lineLength(line)};
    f.caret(at);
    for (int i = 0; i < 20 && !ed.highlighter()->complete(); ++i) f.ctx.update(0);
    f.ctx.paintWindow(f.win);
    f.type(" ");
    f.ctx.paintWindow(f.win);
    std::uint64_t listRows = 0;
    for (int k = 0; k < 60; ++k) {
        CAPTURE(k);
        f.te.resetStats();
        ed.highlighter()->resetStats();
        ed.resetStats();
        font->reset();
        f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"q"});
        f.ctx.update(0);
        f.ctx.paintWindow(f.win);
        REQUIRE(ed.completionOpen());
        CHECK(ed.completionLabels().size() == 130 - static_cast<std::size_t>(k));
        if (k == 0) {
            wb::ListView* list = completionList(f.win);
            REQUIRE(list);
            listRows = static_cast<std::uint64_t>(std::ceil(list->bounds().h / list->rowHeight())) + 1;
            CHECK(list->bounds().h <= CodeEditor::kCompletionRows * list->rowHeight() + 0.5f);
            continue;  // the first key asks and opens the list
        }
        CHECK(ed.stats().requests == 0);
        CHECK(ed.stats().completionItemsScored <= 2000);
        CHECK(f.te.stats().linesLaidOut <= 1);
        CHECK(ed.highlighter()->stats().linesLexed == 1);
        // The typed line (its segment and caret stops) and the list's rows in view.
        CHECK(font->calls() <= 2 + listRows);
    }
    CHECK(never->completions.size() == 1);
}

TEST_CASE("a service throwing from a typed request propagates and the next keystroke asks again") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    svc->throwOnNext = true;
    CHECK_THROWS_AS(f.te.typeText("r"), std::runtime_error);
    CHECK(f.te.document().lineText(1) == "    r");
    CHECK(svc->completions.empty());
    f.te.typeText("e");
    REQUIRE(svc->completions.size() == 1);
    CHECK(svc->completions[0].trigger == TriggerKind::Invoked);
    svc->completionReplies[0](result({"result"}));
    CHECK(ed.completionLabels() == Labels{"result"});
}

TEST_CASE("host code destroying the editor during completion is clean") {
    CodeFixture f(kBody);
    auto ed = std::make_unique<CodeEditor>(f.te, cpp());
    struct Destroying : HostService {
        std::unique_ptr<CodeEditor>* owner = nullptr;
        bool inRequest = false;
        void complete(const wb::code::CompletionRequest& r, wb::code::Reply<CompletionResult> reply) override {
            HostService::complete(r, reply);
            if (inRequest) owner->reset();
        }
    };
    auto svc = std::make_shared<Destroying>();
    svc->owner = &ed;
    ed->addService(svc);
    f.caret({1, 4});
    SUBCASE("from the request") {
        svc->inRequest = true;
        f.type("r");
        CHECK_FALSE(ed);
        CHECK(svc->completionReplies[0].stale());
        f.type("e");
        CHECK(f.te.document().lineText(1) == "    re");
    }
    SUBCASE("from a document handler during the accept") {
        f.type("r");
        svc->completionReplies[0](result({"result"}));
        REQUIRE(ed->completionOpen());
        wb::ScopedConnection c = f.te.document().changed.connect([&ed](const wb::TextChange&) { ed.reset(); });
        f.key(Key::Enter);
        CHECK_FALSE(ed);
        CHECK(f.te.document().lineText(1) == "    result");
        CHECK(completionPopups(f.win) == 0);
    }
    SUBCASE("from a synchronous answer's delivery through a re-entrant command") {
        svc->synchronous = true;
        svc->syncCompletion = result({"result"});
        wb::ScopedConnection c = f.te.edited.connect([&ed] {
            if (ed && ed->completionOpen()) ed.reset();
        });
        f.type("r");
        CHECK_FALSE(ed);
        f.ctx.update(0);
        CHECK(completionPopups(f.win) == 0);
    }
}

TEST_CASE("the TextEdit moved to another window gets the list there") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    svc->synchronous = true;
    svc->syncCompletion = result({"result"});
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("r");
    REQUIRE(ed.completionOpen());
    CHECK(completionPopups(f.win) == 1);
    wb::Window& other = f.ctx.createWindow({.size = {600, 400}});
    auto& col = other.root().add<wb::Column>();
    REQUIRE(f.te.moveTo(col));
    f.ctx.update(0);
    CHECK_FALSE(ed.completionOpen());
    f.te.focus();
    f.te.setSelection(caretAt(1, 5));
    f.ctx.update(0);
    CHECK(ed.triggerCompletion());
    CHECK(ed.completionOpen());
    CHECK(completionPopups(other) == 1);
    f.ctx.update(0);
    CHECK(completionPopups(f.win) == 0);
}

// ---- fix round 1 (Task 8 review) ----------------------------------------------------------------

TEST_CASE("fuzzy matching starts at a word start and ranks contiguous and word-start matches first") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("g");
    svc->completionReplies[0](result({"getValue", "gxvalue", "big_value", "gv", "agv", "get_value", "giveAway"}));
    f.type("V");
    // The case-insensitive prefix "gv" first, then every typed character at a word start
    // (getValue's hump, get_value after '_'), then the other subsequences; "agv" and
    // "big_value" have no "g" at a word start.
    CHECK(ed.completionLabels() == Labels{"gv", "getValue", "get_value", "giveAway", "gxvalue"});
}

TEST_CASE("a caret moved by code with the list open: Enter does not accept there") {
    CodeFixture f("int f() {\n    \n    foo\n}\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("r");
    svc->completionReplies[0](result({"result"}));
    REQUIRE(ed.completionOpen());
    f.te.setSelection(caretAt(2, 7));
    f.key(Key::Enter);
    CHECK_FALSE(ed.completionOpen());
    CHECK(f.te.document().lineText(1) == "    r");
    CHECK(f.te.document().lineText(2) != "    result");
    CHECK(f.te.document().lineText(2).starts_with("    foo"));
    CHECK(ed.stats().staleReplies == 0);
    SUBCASE("Tab and Down too") {
        f.caret({1, 5});
        f.type("e");
        REQUIRE(svc->completionReplies.size() == 2);
        svc->completionReplies[1](result({"result"}));
        REQUIRE(ed.completionOpen());
        f.te.setSelection(caretAt(2, 7));
        f.key(Key::Down);
        CHECK_FALSE(ed.completionOpen());
        CHECK(f.te.caret().line == 3);  // the key went to the TextEdit
    }
}

TEST_CASE("a late answer keeps the highlighted item") {
    CodeFixture f(kBody);
    auto a = std::make_shared<HostService>();
    auto b = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(a, 1);
    ed.addService(b);
    f.caret({1, 4});
    f.type("r");
    a->completionReplies[0](result({"ra", "rb", "rc"}));
    f.key(Key::Down);
    f.key(Key::Down);
    CHECK(completionList(f.win)->currentIndex() == 2);
    b->completionReplies[0](result({"r0", "rz"}));  // r0 sorts first: rc moves to row 3
    CHECK(ed.completionLabels() == Labels{"r0", "ra", "rb", "rc", "rz"});
    CHECK(completionList(f.win)->currentIndex() == 3);
    f.key(Key::Enter);
    CHECK(f.te.document().lineText(1) == "    rc");
    // Typing resets the highlight to the best match.
    f.type(" ");
    f.type("r");
    a->completionReplies[1](result({"ra", "rb"}));
    b->completionReplies[1](result({"rab"}));
    f.key(Key::Down);
    f.type("a");
    CHECK(completionList(f.win)->currentIndex() == 0);
}

TEST_CASE("no completion in read-only") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    svc->synchronous = true;
    svc->syncCompletion = result({"result"});
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.te.setReadOnly(true);
    int hostKeys = 0;
    struct Host final : wb::TextEditPlugin {
        int* n;
        explicit Host(int& c) : n(&c) {}
        bool keyDown(wb::TextEdit&, const wb::KeyEvent& k) override {
            if (k.key == Key::Space && k.mods.ctrl) ++*n;
            return false;
        }
    };
    f.te.addPlugin(std::make_shared<Host>(hostKeys), 0);
    f.key(Key::Space, {.ctrl = true});
    CHECK(svc->completions.empty());
    CHECK(hostKeys == 1);  // not consumed
    CHECK_FALSE(ed.triggerCompletion());
    CHECK_FALSE(ed.completionOpen());
}

TEST_CASE("typing in comments and strings does not ask, Primary+Space still does") {
    CodeFixture f("int f() {\n    \n}\n");
    auto svc = std::make_shared<HostService>();
    svc->triggers = ".";
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("/");
    f.type("/");
    f.type(" ");
    f.type("h");
    f.type(".");
    CHECK(svc->completions.empty());
    f.key(Key::Enter);
    f.type("\"");
    f.type("a");
    f.type(".");
    CHECK(svc->completions.empty());
    f.key(Key::Space, {.ctrl = true});
    CHECK(svc->completions.size() == 1);
}

TEST_CASE("an item range that does not hold the caret's word is replaced by the word range") {
    CodeFixture f("abc defgh\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({0, 9});
    CHECK(ed.triggerCompletion());
    CompletionResult r;
    r.items.push_back(CompletionItem{.label = "defghij", .range = TextRange{{0, 0}, {0, 3}}});
    svc->completionReplies[0](std::move(r));
    f.key(Key::Enter);
    CHECK(f.te.document().lineText(0) == "abc defghij");
    CHECK(f.te.caret() == TextPosition{0, 11});
    // A range holding the word (and more after the caret) is used.
    f.caret({0, 6});
    CHECK(ed.triggerCompletion());
    r = {};
    r.items.push_back(CompletionItem{.label = "dexx", .range = TextRange{{0, 4}, {0, 11}}});
    svc->completionReplies[1](std::move(r));
    f.key(Key::Enter);
    CHECK(f.te.document().lineText(0) == "abc dexx");
}

TEST_CASE("a double click accepts as an input event") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("r");
    svc->completionReplies[0](result({"repeat", "result"}));
    f.ctx.update(0);
    int edited = 0;
    wb::ScopedConnection c = f.te.edited.connect([&edited] { ++edited; });
    wb::ListView* list = completionList(f.win);
    const wb::Rect b = list->bounds();
    const wb::Vec2 row1{b.x + 20, b.y + list->rowHeight() * 1.5f};
    f.click(row1);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, row1, 0, 0, 2, {}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, row1, 0, 0, 0, {}});
    f.ctx.update(0);
    CHECK(f.te.document().lineText(1) == "    result");
    CHECK(edited == 1);
    CHECK(svc->completions.size() == 1);  // the accepted text asks nothing
    CHECK_FALSE(ed.completionOpen());
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.text() == kBody);
}

TEST_CASE("after a trigger character the next word asks every service") {
    CodeFixture f(kBody);
    auto dot = std::make_shared<HostService>();
    dot->triggers = ".";
    auto host = std::make_shared<HostService>();  // no triggers
    CodeEditor ed(f.te, cpp());
    ed.addService(dot, 1);
    ed.addService(host);
    f.caret({1, 4});
    f.type("a");
    f.type(".");
    CHECK(dot->completions.size() == 2);
    CHECK(host->completions.size() == 1);
    dot->completionReplies[1](result({"size"}));
    f.type("s");
    REQUIRE(host->completions.size() == 2);
    CHECK(host->completions[1].trigger == TriggerKind::Invoked);
    CHECK(host->completions[1].position == TextPosition{1, 7});
    CHECK(dot->completions.size() == 2);
    host->completionReplies[1](result({"swap"}));
    CHECK(ed.completionLabels() == Labels{"size", "swap"});
    f.type("w");
    CHECK(host->completions.size() == 2);  // asked once per word
    // A session ended by Escape: the next word asks every service.
    f.key(Key::Escape);
    f.type(" ");
    f.type("b");
    CHECK(dot->completions.size() == 3);
    CHECK(host->completions.size() == 3);
}

TEST_CASE("a multi-caret accept replaces a matching prefix and inserts the rest elsewhere") {
    CodeFixture f("int f() {\n    re\n    xre\n    q\n}\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 6});
    // Primary on line 1 (prefix "re"); line 2 ends in "re" too (inside "xre"); line 3 does not.
    f.te.setSelections({caretAt(1, 6), caretAt(2, 7), caretAt(3, 5)}, 0);
    CHECK(ed.triggerCompletion());
    svc->completionReplies[0](result({"result"}));
    f.key(Key::Enter);
    CHECK(f.te.text() == "int f() {\n    result\n    xresult\n    qsult\n}\n");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(1, 10), caretAt(2, 11), caretAt(3, 9)});
}

TEST_CASE("the list fits beside the caret and flips above when that is larger") {
    std::string text;
    for (int i = 0; i < 100; ++i) text += "line " + std::to_string(i) + "\n";
    CodeFixture f(text, {600, 200});
    auto svc = std::make_shared<HostService>();
    svc->synchronous = true;
    for (int i = 0; i < 30; ++i) svc->syncCompletion.items.push_back({.label = "z" + std::to_string(100 + i)});
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    const auto [first, last] = f.te.visibleLines();
    REQUIRE(last - first >= 8);
    for (std::size_t line = first; line < last; ++line) {
        CAPTURE(line);
        f.caret({line, 0});
        f.type("z");
        REQUIRE(ed.completionOpen());
        f.ctx.update(0);
        f.ctx.update(0);
        const auto check = [&] {
            const wb::Rect row = *f.te.rectAt({line, 0});
            const wb::Rect p = completionPopup(f.win)->bounds();
            // Never over the typed line, on the side with more room.
            const bool below = p.y >= row.y + row.h - 0.5f, above = p.y + p.h <= row.y + 0.5f;
            CHECK((below || above));
            const wb::Rect area = f.win.contentRect();
            CHECK(above == (row.y - area.y > area.y + area.h - (row.y + row.h)));
        };
        check();
        // Scrolled by a line (the popup follows its word): still beside it.
        const float y = f.te.scrollOffset().y;
        f.te.setScrollOffset({0, y + (line % 2 ? 1 : -1) * f.te.lineHeight()});
        f.ctx.update(0);
        f.ctx.update(0);
        if (ed.completionOpen()) check();
        f.te.setScrollOffset({0, y});
        f.ctx.update(0);
        f.key(Key::Escape);
        f.key(Key::Backspace);
    }
}

TEST_CASE("typing on a long line reads a bounded window around the caret") {
    std::string line(1 << 18, 'x');
    for (std::size_t i = 64; i < line.size(); i += 64) line[i] = ' ';
    CodeFixture f("int f() {\n" + line + "\n}\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, line.size()});
    for (const char* k : {" ", "a", "b", "c", " ", ";"}) {
        CAPTURE(k);
        ed.resetStats();
        f.type(k);
        CHECK(ed.stats().completionBytesRead <= 2 * 256);
        if (std::string_view(k) == "b") CHECK(ed.stats().completionBytesRead > 0);  // it is counted
    }
    svc->completionReplies.back()(result({"abc"}));
}

TEST_CASE("a double click accept shows no typed text to plug-ins") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    struct Spy final : wb::TextEditPlugin {
        std::vector<std::string> seen;
        int edits = 0;
        bool textInput(wb::TextEdit&, std::string_view t) override {
            seen.emplace_back(t);
            return false;
        }
        void edited(wb::TextEdit&) override { ++edits; }
    };
    auto spy = std::make_shared<Spy>();
    f.te.addPlugin(spy, 200);
    f.caret({1, 4});
    f.type("r");
    svc->completionReplies[0](result({"repeat", "result"}));
    f.ctx.update(0);
    spy->seen.clear();
    spy->edits = 0;
    wb::ListView* list = completionList(f.win);
    const wb::Rect b = list->bounds();
    const wb::Vec2 row1{b.x + 20, b.y + list->rowHeight() * 1.5f};
    f.click(row1);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, row1, 0, 0, 2, {}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, row1, 0, 0, 0, {}});
    f.ctx.update(0);
    CHECK(f.te.document().lineText(1) == "    result");
    CHECK(spy->seen.empty());
    CHECK(spy->edits == 1);  // the hooks still see an input event's edit
}

// ---- 2f-2 Task 6 (P2): a superseded reply's on-stale callback that edits ------------------------

namespace {

// A host service whose requests must be at the document's revision now and inside the document.
class CurrentRevisionService : public HostService {
public:
    void complete(const wb::code::CompletionRequest& r, wb::code::Reply<CompletionResult> reply) override {
        REQUIRE(r.doc);
        CHECK(r.revision == r.doc->document->revision());
        CHECK(r.doc->document->clamp(r.position) == r.position);
        HostService::complete(r, std::move(reply));
    }
};

}  // namespace

TEST_CASE("an editing onStale makes the next request at the document's revision") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<CurrentRevisionService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.type("r");
    REQUIRE(svc->completions.size() == 1);
    svc->completionReplies[0](result({"ra", "rab", "rb"}, true));
    f.type("a");  // the answer was incomplete: asked again, pending
    REQUIRE(svc->completions.size() == 2);
    int edits = 0;
    svc->completionReplies[1].onStale([&] {
        ++edits;
        f.te.document().replace({{1, 0}, {1, 0}}, "x");  // before the caret, on its line
    });
    f.type("b");  // asks again: the pending reply is superseded and its callback edits first
    CHECK(edits == 1);
    CHECK(f.te.document().lineText(1) == "x    rab");
    REQUIRE(svc->completions.size() == 3);
    CHECK(svc->completions[2].trigger == TriggerKind::Incomplete);
    CHECK(svc->completions[2].revision == f.te.document().revision());
    CHECK(svc->completions[2].position == f.te.caret());
    CHECK(f.te.caret() == TextPosition{1, 8});
    // The rebuilt request's answer is current: it keeps its range.
    CompletionResult r;
    r.items.push_back(CompletionItem{.label = "rabbit", .range = TextRange{{1, 5}, {1, 8}}});
    svc->completionReplies[2](std::move(r));
    REQUIRE(ed.completionLabels() == Labels{"rabbit"});
    f.key(Key::Enter);
    CHECK(f.te.document().lineText(1) == "x    rabbit");
}
