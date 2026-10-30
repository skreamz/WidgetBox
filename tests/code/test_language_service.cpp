#include <doctest/doctest.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "code_fixture.hpp"
#include "highlight_fixture.hpp"
#include "widgetbox/code.hpp"

// The language-service interface (Reply, DocumentInfo, open/close) and CodeEditor's core: options,
// services, document replacement, reply staleness and lifetime.

namespace {

using wb::TextPosition;
using wb::code::AutoIndentPlugin;
using wb::code::CodeEditor;
using wb::code::CodeOptions;
using wb::code::CompletionResult;
using wb::code::cppLexer;
using wb::code::Diagnostic;
using wb::code::LineCommandsPlugin;
using wb::code::luaLexer;
using wb::code::PairingPlugin;
using wb::code::Reply;
using wb::code::Severity;
using wb::code::TriggerKind;
using wb::code::test::CodeFixture;
using wb::code::test::HostService;

CodeOptions cpp() {
    CodeOptions o;
    o.uri = "file:///a.cpp";
    o.lexer = cppLexer();
    return o;
}

Diagnostic diag(std::size_t line, std::size_t from, std::size_t to, std::string msg) {
    return {{{line, from}, {line, to}}, Severity::Error, std::move(msg), {}, {}};
}

}  // namespace

TEST_CASE("a reply delivers once and later calls do nothing") {
    auto slot = std::make_shared<wb::code::detail::ReplySlot<int>>();
    std::vector<int> got;
    slot->deliver = [&got](int&& v) { got.push_back(v); };
    const Reply<int> reply(slot);
    const Reply<int> copy = reply;
    CHECK_FALSE(reply.stale());
    copy(7);
    CHECK(got == std::vector<int>{7});
    CHECK(reply.stale());
    CHECK(copy.stale());
    reply(8);
    copy(9);
    CHECK(got == std::vector<int>{7});
    // Cleared by the editor: stale, and a call does nothing.
    auto cleared = std::make_shared<wb::code::detail::ReplySlot<int>>();
    cleared->deliver = [&got](int&& v) { got.push_back(v); };
    const Reply<int> r2(cleared);
    cleared->deliver = nullptr;
    CHECK(r2.stale());
    r2(1);
    CHECK(got.size() == 1);
    // A default Reply has no editor.
    const Reply<int> none;
    CHECK(none.stale());
    none(3);
    // A delivery that makes another call (re-entrant) is not delivered twice.
    auto slot3 = std::make_shared<wb::code::detail::ReplySlot<int>>();
    Reply<int> r3(slot3);
    int calls = 0;
    slot3->deliver = [&](int&&) {
        ++calls;
        r3(2);
    };
    r3(1);
    CHECK(calls == 1);
}

TEST_CASE("a reply after the editor is gone is a no-op") {
    CodeFixture f("int x;\n");
    auto svc = std::make_shared<HostService>();
    Reply<CompletionResult> kept;
    {
        CodeEditor ed(f.te, cpp());
        ed.addService(svc);
        f.caret({0, 4});
        CHECK(ed.triggerCompletion());
        REQUIRE(svc->completionReplies.size() == 1);
        kept = svc->completionReplies[0];
        CHECK_FALSE(kept.stale());
    }
    CHECK(svc->closes == 1);
    CHECK(kept.stale());
    kept(CompletionResult{{{.label = "x"}}, false});  // nothing to deliver to: ASan-clean
    svc->completionReplies.clear();
    kept(CompletionResult{});
    CHECK(f.te.plugins().empty());
}

TEST_CASE("a newer request makes the older reply stale") {
    CodeFixture f("int abc;\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({0, 7});
    CHECK(ed.triggerCompletion());
    CHECK(ed.triggerCompletion());
    REQUIRE(svc->completionReplies.size() == 2);
    CHECK(svc->completionReplies[0].stale());
    CHECK_FALSE(svc->completionReplies[1].stale());
    CHECK(ed.stats().requests == 2);
    CHECK(ed.stats().staleReplies == 1);
    svc->completionReplies[0](CompletionResult{});  // a no-op
    CHECK_FALSE(svc->completionReplies[1].stale());
    // The request: Invoked at the primary caret, at the document's revision, on the open document.
    const auto& req = svc->completions[1];
    CHECK(req.trigger == TriggerKind::Invoked);
    CHECK(req.triggerCharacter.empty());
    CHECK(req.position == TextPosition{0, 7});
    CHECK(req.revision == f.te.document().revision());
    CHECK(req.doc == ed.documentInfo());
    svc->completionReplies[1](CompletionResult{});
    CHECK(svc->completionReplies[1].stale());
    CHECK(ed.stats().staleReplies == 1);
    ed.resetStats();
    CHECK(ed.stats().requests == 0);
}

TEST_CASE("services open and close with the document") {
    CodeFixture f("int x;\n");
    f.te.setIndentUsingSpaces(true, 2);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    CHECK(svc->opens == 0);
    ed.addService(svc);
    CHECK(svc->opens == 1);
    CHECK(svc->closes == 0);
    REQUIRE(svc->doc);
    CHECK(svc->doc == ed.documentInfo());
    CHECK(svc->doc->uri == "file:///a.cpp");
    CHECK(svc->doc->languageId == "cpp");
    CHECK(svc->doc->document == f.te.sharedDocument());
    CHECK(svc->doc->insertSpaces);
    CHECK(svc->doc->tabSize == 2);
    ed.addService(svc);  // already added: nothing
    CHECK(svc->opens == 1);

    SUBCASE("setText closes and opens again with a new DocumentInfo") {
        f.caret({0, 4});
        CHECK(ed.triggerCompletion());
        const auto first = svc->doc;
        f.te.setText("int y;\n");
        CHECK(svc->closes == 0);  // after the call
        CHECK(svc->completionReplies[0].stale());
        f.ctx.update(0);
        CHECK(svc->closes == 1);
        CHECK(svc->opens == 2);
        CHECK(svc->doc != first);
        CHECK(svc->doc == ed.documentInfo());
        CHECK(svc->doc->uri == first->uri);
        CHECK(svc->completionReplies[0].stale());
    }
    SUBCASE("setDocument then an edit before any update is seen at the next call") {
        f.caret({0, 4});
        CHECK(ed.triggerCompletion());
        auto other = std::make_shared<wb::TextDocument>("local y = 1\n");
        f.te.setDocument(other);
        other->replace({{0, 0}, {0, 0}}, "-- x\n");  // by code, before any update
        CHECK(svc->opens == 1);                      // setDocument emits nothing
        f.ctx.update(0);                             // seen through visibleLinesChanged
        CHECK(svc->closes == 1);
        CHECK(svc->opens == 2);
        CHECK(svc->doc->document == other);
        CHECK(svc->completionReplies[0].stale());
        // Seen by a command too, without an update.
        auto third = std::make_shared<wb::TextDocument>("z\n");
        f.te.setDocument(third);
        CHECK(ed.triggerCompletion());
        CHECK(svc->opens == 3);
        CHECK(svc->completions.back().doc->document == third);
    }
    SUBCASE("setDocument away and back in one go is a replacement") {
        const auto mine = f.te.sharedDocument();
        f.te.setDocument(std::make_shared<wb::TextDocument>("b\n"));
        f.te.setDocument(mine);
        f.ctx.update(0);
        CHECK(svc->closes == 1);
        CHECK(svc->opens == 2);
        CHECK(svc->doc->document == mine);
    }
    SUBCASE("removeService and destruction close it") {
        CHECK(ed.removeService(*svc));
        CHECK(svc->closes == 1);
        CHECK_FALSE(ed.removeService(*svc));
        auto second = std::make_shared<HostService>();
        {
            CodeFixture g("int z;\n");
            CodeEditor ed2(g.te, cpp());
            ed2.addService(second);
            CHECK(second->opens == 1);
        }
        CHECK(second->closes == 1);
    }
    SUBCASE("setUri and a lexer of another language open it again") {
        ed.setUri("file:///a.cpp");  // the same: nothing
        CHECK(svc->opens == 1);
        ed.setUri("file:///b.cpp");
        CHECK(svc->closes == 1);
        CHECK(svc->opens == 2);
        CHECK(svc->doc->uri == "file:///b.cpp");
        ed.setLexer(cppLexer());  // the same lexer
        CHECK(svc->opens == 2);
        ed.setLexer(luaLexer());
        CHECK(svc->closes == 2);
        CHECK(svc->opens == 3);
        CHECK(svc->doc->languageId == "lua");
        REQUIRE(ed.highlighter());
        CHECK(ed.highlighter()->lexer() == luaLexer());
        ed.setLexer(nullptr);
        CHECK(ed.highlighter() == nullptr);
        CHECK(svc->doc->languageId.empty());
    }
    SUBCASE("an explicit languageId stays") {
        auto svc2 = std::make_shared<HostService>();
        CodeOptions o = cpp();
        o.languageId = "objective-cpp";
        CodeFixture g("x\n");
        CodeEditor e2(g.te, o);
        e2.addService(svc2);
        CHECK(svc2->doc->languageId == "objective-cpp");
        e2.setLexer(luaLexer());
        CHECK(svc2->opens == 1);
    }
}

TEST_CASE("a service that does not handle the document is not opened") {
    struct Picky : HostService {
        bool handles(const wb::code::DocumentInfo& d) const override { return d.languageId == "lua"; }
    };
    CodeFixture f("x\n");
    auto svc = std::make_shared<Picky>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    CHECK(svc->opens == 0);
    f.caret({0, 1});
    CHECK_FALSE(ed.triggerCompletion());
    ed.setLexer(luaLexer());
    CHECK(svc->opens == 1);
    CHECK(ed.triggerCompletion());
}

TEST_CASE("a service whose features change is asked by its current features") {
    CodeFixture f("int abc;\n");
    auto svc = std::make_shared<HostService>();
    svc->featureSet = 0;
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({0, 7});
    CHECK_FALSE(ed.triggerCompletion());
    CHECK(svc->completions.empty());
    svc->featureSet = wb::code::FeatureCompletion;
    CHECK(ed.triggerCompletion());
    CHECK(svc->completions.size() == 1);
    // Diagnostics are accepted whatever features() says.
    svc->featureSet = 0;
    svc->publish({diag(0, 4, 7, "unused")});
    CHECK(ed.diagnostics().size() == 1);
}

TEST_CASE("a throwing service propagates and the next request works") {
    CodeFixture f("int abc;\n");
    auto svc = std::make_shared<HostService>();
    auto low = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc, 10);
    ed.addService(low, 0);
    f.caret({0, 7});
    svc->throwOnNext = true;
    CHECK_THROWS_AS(ed.triggerCompletion(), std::runtime_error);
    CHECK(svc->completions.empty());
    CHECK(low->completions.empty());  // the exception stopped the round
    CHECK(ed.triggerCompletion());
    REQUIRE(svc->completionReplies.size() == 1);
    REQUIRE(low->completionReplies.size() == 1);
    CHECK_FALSE(svc->completionReplies[0].stale());
    CHECK_FALSE(low->completionReplies[0].stale());
    // The editor still works: typing, diagnostics.
    f.type("d");
    CHECK(f.te.document().lineText(0) == "int abcd;");
    svc->publish({diag(0, 0, 3, "e")});
    CHECK(ed.diagnostics().size() == 1);
}

TEST_CASE("removing a service while its request is pending stales its reply") {
    CodeFixture f("int abc;\n");
    auto svc = std::make_shared<HostService>();
    auto other = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    ed.addService(other);
    f.caret({0, 7});
    CHECK(ed.triggerCompletion());
    CHECK(ed.removeService(*svc));
    CHECK(svc->completionReplies[0].stale());
    CHECK_FALSE(other->completionReplies[0].stale());
    CHECK(ed.stats().staleReplies == 1);
    svc->completionReplies[0](CompletionResult{});  // a no-op
    // A service removing itself from inside its request.
    struct SelfRemoving : HostService {
        CodeEditor* ed = nullptr;
        void complete(const wb::code::CompletionRequest& r, Reply<CompletionResult> reply) override {
            HostService::complete(r, reply);
            ed->removeService(*this);
        }
    };
    auto self = std::make_shared<SelfRemoving>();
    self->ed = &ed;
    ed.addService(self, 5);
    CHECK(ed.triggerCompletion());
    CHECK(self->closes == 1);
    CHECK(self->completionReplies[0].stale());
    CHECK(other->completionReplies.size() == 2);  // the round went on
}

TEST_CASE("destroying the TextEdit first leaves the CodeEditor inert") {
    CodeFixture f("int abc;\nint d;\n");
    auto svc = std::make_shared<HostService>();
    auto ed = std::make_unique<CodeEditor>(f.te, cpp());
    ed->addService(svc);
    svc->publish({diag(0, 4, 7, "e"), diag(1, 4, 5, "f")});
    f.caret({0, 7});
    CHECK(ed->triggerCompletion());
    const Reply<CompletionResult> pending = svc->completionReplies[0];
    int changed = 0;
    ed->onDiagnosticsChanged([&changed] { ++changed; });

    f.te.remove();
    f.ctx.update(0);
    CHECK(svc->closes == 1);
    CHECK(pending.stale());
    pending(CompletionResult{});
    CHECK(ed->textEdit() == nullptr);
    CHECK(ed->highlighter() == nullptr);
    CHECK(ed->documentInfo() == nullptr);
    CHECK_FALSE(ed->triggerCompletion());
    CHECK_FALSE(ed->triggerSignatureHelp());
    CHECK_FALSE(ed->goToDefinition());
    CHECK_FALSE(ed->goToDefinition({0, 0}));
    CHECK_FALSE(ed->formatDocument());
    CHECK_FALSE(ed->nextDiagnostic());
    CHECK_FALSE(ed->nextDiagnostic(false));
    CHECK(ed->diagnostics().empty());
    CHECK(ed->diagnosticsAt({0, 5}).empty());
    CHECK_FALSE(ed->completionOpen());
    CHECK(ed->completionLabels().empty());
    CHECK_FALSE(ed->hoverOpen());
    CHECK_FALSE(ed->signatureOpen());
    CHECK_FALSE(ed->removeService(*svc));
    auto late = std::make_shared<HostService>();
    ed->addService(late);
    CHECK(late->opens == 0);
    ed->setLexer(luaLexer());
    ed->setUri("file:///z");
    CHECK(changed == 0);
    ed.reset();  // clean (ASan)
    CHECK(svc->closes == 1);
}

TEST_CASE("options install the plug-ins, line numbers, tag and folding") {
    const std::string text = "if (a) {\n    b;\n}\nc;\n";
    SUBCASE("defaults") {
        CodeFixture f(text);
        CHECK(f.te.tag().empty());
        CHECK_FALSE(f.te.lineNumbers());
        CodeEditor ed(f.te, cpp());
        CHECK(ed.textEdit() == &f.te);
        CHECK(f.te.tag() == "code");
        CHECK(f.te.lineNumbers());
        const auto plugins = f.te.plugins();
        // The editor's own (100), its snippet session's (90), pairing, auto-indent, line commands.
        REQUIRE(plugins.size() == 5);
        CHECK(std::dynamic_pointer_cast<PairingPlugin>(plugins[2]));
        CHECK(std::dynamic_pointer_cast<AutoIndentPlugin>(plugins[3]));
        CHECK(std::dynamic_pointer_cast<LineCommandsPlugin>(plugins[4]));
        REQUIRE(ed.highlighter());
        CHECK(ed.highlighter()->lexer() == cppLexer());
        // The diagnostics gutter column is one line high.
        CHECK(f.te.gutterWidth() > 0);
        // Folding by indentation: at once, then kFoldRefreshSeconds after the last change.
        REQUIRE(f.te.foldRegions().size() == 1);
        CHECK(f.te.foldRegions()[0] == wb::FoldRegion{0, 1});
        f.te.document().replace({{3, 2}, {3, 2}}, "\n    d;");
        f.ctx.update(0);
        CHECK(f.te.foldRegions().size() == 1);
        f.ctx.update(CodeEditor::kFoldRefreshSeconds * 0.6);
        f.te.document().replace({{4, 6}, {4, 6}}, " ");  // restarts the delay
        f.ctx.update(CodeEditor::kFoldRefreshSeconds * 0.6);
        CHECK(f.te.foldRegions().size() == 1);
        f.ctx.update(CodeEditor::kFoldRefreshSeconds * 0.6);
        REQUIRE(f.te.foldRegions().size() == 2);
        CHECK(f.te.foldRegions()[1] == wb::FoldRegion{3, 4});
    }
    SUBCASE("a host tag is kept and options turn parts off") {
        CodeFixture f(text);
        f.te.setTag("mine");
        CodeOptions o = cpp();
        o.pairing = false;
        o.lineCommands = false;
        o.lineNumbers = false;
        o.indentFolding = false;
        o.diagnosticsGutter = false;
        CodeEditor ed(f.te, o);
        CHECK(f.te.tag() == "mine");
        CHECK_FALSE(f.te.lineNumbers());
        CHECK(f.te.foldRegions().empty());
        CHECK(f.te.gutterWidth() == 0);
        const auto plugins = f.te.plugins();
        REQUIRE(plugins.size() == 3);
        CHECK(std::dynamic_pointer_cast<AutoIndentPlugin>(plugins[2]));
    }
    SUBCASE("without a lexer: no highlighter or editing plug-ins until one is set") {
        CodeFixture f(text);
        CodeEditor ed(f.te);
        CHECK(ed.highlighter() == nullptr);
        CHECK(f.te.plugins().size() == 2);
        ed.setLexer(luaLexer());
        CHECK(ed.highlighter());
        CHECK(f.te.plugins().size() == 5);
        ed.setLexer(cppLexer());
        CHECK(f.te.plugins().size() == 5);
        CHECK(std::dynamic_pointer_cast<PairingPlugin>(f.te.plugins()[2]));
    }
    SUBCASE("a second editor on the same TextEdit throws and changes nothing") {
        // With or without the gutter column (the editor's plug-in marks the TextEdit taken).
      for (const bool gutter : {true, false}) {
        CAPTURE(gutter);
        CodeFixture f(text);
        CodeOptions o = cpp();
        o.diagnosticsGutter = gutter;
        CodeEditor ed(f.te, o);
        auto svc = std::make_shared<HostService>();
        ed.addService(svc);
        svc->publish({{{{0, 0}, {0, 2}}, Severity::Error, "x", {}, {}}});
        const float width = f.te.gutterWidth();
        CodeOptions second = cpp();
        second.diagnosticsGutter = false;
        second.tag = "other";
        CHECK_THROWS_AS(CodeEditor(f.te, second), std::invalid_argument);
        CHECK_THROWS_AS(CodeEditor(f.te, o), std::invalid_argument);
        CHECK(f.te.gutterWidth() == width);
        CHECK(f.te.tag() == "code");
        CHECK(f.te.plugins().size() == 5);
        CHECK(f.te.foldRegions().size() == 1);
        CHECK(f.te.decorations(f.te.decorationLayer("diagnostics", 10)).size() == 1);
        CHECK(ed.diagnostics().size() == 1);
      }
    }
    SUBCASE("destroying the editor removes what it added") {
        CodeFixture f(text);
        {
            CodeEditor ed(f.te, cpp());
            CHECK(f.te.plugins().size() == 5);
        }
        CHECK(f.te.plugins().empty());
        CHECK(f.te.foldRegions().empty());
        CHECK(f.te.lineSpans(f.te.spanLayer("syntax"), 0).empty());
        // A second editor can attach again.
        CodeEditor again(f.te, cpp());
        CHECK(f.te.plugins().size() == 5);
    }
}

// ---- Task 7 review ----------------------------------------------------------------------------------

TEST_CASE("a reply's on-stale callback runs once when it goes stale") {
    CodeFixture f("int abc;\n");
    auto svc = std::make_shared<HostService>();
    auto ed = std::make_unique<CodeEditor>(f.te, cpp());
    ed->addService(svc);
    f.caret({0, 7});
    std::vector<std::string> events;
    struct Logged : HostService {
        std::vector<std::string>* log = nullptr;
        void complete(const wb::code::CompletionRequest& r, Reply<CompletionResult> reply) override {
            log->push_back("request " + std::to_string(completions.size()));
            HostService::complete(r, reply);
        }
    };
    auto logged = std::make_shared<Logged>();
    logged->log = &events;
    ed->addService(logged);

    SUBCASE("a newer request stales it before the new request is made") {
        CHECK(ed->triggerCompletion());
        logged->completionReplies[0].onStale([&] { events.push_back("stale 0"); });
        CHECK(ed->triggerCompletion());
        CHECK(events == std::vector<std::string>{"request 0", "stale 0", "request 1"});
        CHECK(ed->triggerCompletion());  // called once only
        CHECK(events.size() == 4);
    }
    SUBCASE("an answered reply never calls it") {
        CHECK(ed->triggerCompletion());
        int n = 0;
        logged->completionReplies[0].onStale([&n] { ++n; });
        logged->completionReplies[0](CompletionResult{});
        CHECK(ed->triggerCompletion());
        CHECK(n == 0);
        logged->completionReplies[0].onStale([&n] { ++n; });  // answered: dropped
        CHECK(n == 0);
    }
    SUBCASE("removal, a document replacement and the editor's end stale it") {
        CHECK(ed->triggerCompletion());
        int removed = 0, replaced = 0, gone = 0;
        logged->completionReplies[0].onStale([&removed] { ++removed; });
        svc->completionReplies[0].onStale([&replaced] { ++replaced; });
        CHECK(ed->removeService(*logged));
        CHECK(removed == 1);
        f.te.setText("int x;\n");
        f.ctx.update(0);
        CHECK(replaced == 1);
        f.caret({0, 4});
        CHECK(ed->triggerCompletion());
        svc->completionReplies[1].onStale([&gone] { ++gone; });
        ed.reset();
        CHECK(gone == 1);
        CHECK(removed == 1);
        CHECK(replaced == 1);
    }
    SUBCASE("on a stale or empty reply it runs at once") {
        int n = 0;
        Reply<CompletionResult>().onStale([&n] { ++n; });
        CHECK(n == 1);
        CHECK(ed->triggerCompletion());
        CHECK(ed->triggerCompletion());
        svc->completionReplies[0].onStale([&n] { ++n; });
        CHECK(n == 2);
    }
    SUBCASE("a throwing callback propagates from the call that staled it, which still went on") {
        CHECK(ed->triggerCompletion());
        svc->completionReplies[0].onStale([] { throw std::runtime_error("cancel failed"); });
        CHECK_THROWS_AS(ed->triggerCompletion(), std::runtime_error);
        CHECK(ed->triggerCompletion());
        CHECK_FALSE(svc->completionReplies.back().stale());
    }
    SUBCASE("a callback that re-enters the editor") {
        CHECK(ed->triggerCompletion());
        logged->completionReplies[0].onStale([&] { ed->removeService(*svc); });
        CHECK(ed->triggerCompletion());
        CHECK(svc->closes == 1);
        CHECK(logged->completions.size() == 2);
    }
}

TEST_CASE("a service throwing from close or open while the document is replaced leaves the editor on the new one") {
    struct Throwing : HostService {
        bool throwClose = false, throwOpen = false;
        void open(const std::shared_ptr<const wb::code::DocumentInfo>& d, wb::code::DiagnosticSink& s) override {
            HostService::open(d, s);
            if (throwOpen) {
                throwOpen = false;
                throw std::runtime_error("open");
            }
        }
        void close(const wb::code::DocumentInfo& d) override {
            HostService::close(d);
            if (throwClose) {
                throwClose = false;
                throw std::runtime_error("close");
            }
        }
    };
    CodeFixture f("int a;\n");
    CodeEditor ed(f.te, cpp());
    auto t = std::make_shared<Throwing>();
    auto other = std::make_shared<HostService>();
    ed.addService(t, 10);
    ed.addService(other, 0);
    f.caret({0, 1});

    SUBCASE("close throws during setDocument") {
        t->throwClose = true;
        auto replacement = std::make_shared<wb::TextDocument>("int b;\n");
        f.te.setDocument(replacement);
        CHECK_THROWS_AS(ed.triggerCompletion(), std::runtime_error);
        CHECK(ed.documentInfo()->document == replacement);
        CHECK(t->isOpen);
        CHECK(other->isOpen);
        CHECK(t->doc->document == replacement);
        CHECK(other->doc->document == replacement);
        CHECK(ed.triggerCompletion());
        CHECK(t->completions.back().doc->document == replacement);
        CHECK(t->completions.back().revision == replacement->revision());
        CHECK(t->opens == 2);
        CHECK(other->opens == 2);
    }
    SUBCASE("open throws during setUri") {
        t->throwOpen = true;
        CHECK_THROWS_AS(ed.setUri("file:///b.cpp"), std::runtime_error);
        CHECK(other->isOpen);
        CHECK(other->doc->uri == "file:///b.cpp");
        CHECK(t->isOpen);  // told, even though it threw
        f.ctx.update(0);
        CHECK(other->opens == 2);
        CHECK(ed.triggerCompletion());
        CHECK(other->completions.back().doc->uri == "file:///b.cpp");
        // It still gets its close.
        CHECK(ed.removeService(*t));
        CHECK(t->closes == 2);
    }
    SUBCASE("close throws during setText") {
        t->throwClose = true;
        CHECK_NOTHROW(f.te.setText("int c;\n"));  // the services are told after the call
        CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
        CHECK(other->opens == 2);
        CHECK(t->opens == 2);
        CHECK(ed.triggerCompletion());
        CHECK(other->completions.back().revision == f.te.document().revision());
        CHECK(other->completions.back().doc == ed.documentInfo());
    }
}

TEST_CASE("removeService says the diagnostics changed even when close throws") {
    struct ThrowClose : HostService {
        void close(const wb::code::DocumentInfo& d) override {
            HostService::close(d);
            throw std::runtime_error("close");
        }
    };
    CodeFixture f("int a;\n");
    CodeEditor ed(f.te, cpp());
    auto svc = std::make_shared<ThrowClose>();
    ed.addService(svc);
    svc->publish({{{{0, 0}, {0, 3}}, Severity::Error, "x", {}, {}}});
    int changed = 0;
    ed.onDiagnosticsChanged([&changed] { ++changed; });
    CHECK_THROWS_AS(ed.removeService(*svc), std::runtime_error);
    CHECK(changed == 1);
    CHECK(ed.diagnostics().empty());
    CHECK(f.te.decorations(f.te.decorationLayer("diagnostics", 10)).empty());
}

TEST_CASE("the one-editor guard does not depend on the editor's plug-in") {
    CodeFixture f("if (a) {\n    b;\n}\n");
    CodeOptions o = cpp();
    o.diagnosticsGutter = false;
    auto ed = std::make_unique<CodeEditor>(f.te, o);
    for (const auto& p : f.te.plugins()) f.te.removePlugin(*p);  // a host clearing every plug-in
    CHECK(f.te.plugins().empty());
    const auto regions = f.te.foldRegions().size();
    CHECK_THROWS_AS(CodeEditor(f.te, o), std::invalid_argument);
    CHECK(f.te.plugins().empty());
    CHECK(f.te.foldRegions().size() == regions);
    // Released by the editor's end (and by the TextEdit's): another one attaches then.
    ed.reset();
    CodeEditor again(f.te, o);
    CHECK(again.textEdit() == &f.te);
}

TEST_CASE("a TextEdit destroyed under its editor releases the guard") {
    CodeFixture f("x\n");
    auto ed = std::make_unique<CodeEditor>(f.te);
    f.te.remove();
    auto& fresh = f.win.root().add<wb::TextEdit>();  // may reuse the address
    CHECK_NOTHROW(CodeEditor{fresh});
    ed.reset();
}

// ---- the final review: host code after a reset or a replacement, never inside it ----------------

namespace {

struct ThrowingOpenClose : HostService {
    bool throwOpen = false, throwClose = false;
    void open(const std::shared_ptr<const wb::code::DocumentInfo>& d, wb::code::DiagnosticSink& s) override {
        HostService::open(d, s);
        if (std::exchange(throwOpen, false)) throw std::runtime_error("open");
    }
    void close(const wb::code::DocumentInfo& d) override {
        HostService::close(d);
        if (std::exchange(throwClose, false)) throw std::runtime_error("close");
    }
};

}  // namespace

TEST_CASE("a service throwing from open during setText leaves a second view consistent") {
    CodeFixture f("int x;\nint y;\n");
    CodeEditor c0(f.te, cpp());
    auto s0 = std::make_shared<ThrowingOpenClose>();
    c0.addService(s0);
    // A second view on the same document, opened after the first one's editor: its handlers come
    // later in the document's signals.
    wb::TextEdit& t1 = f.win.root().add<wb::TextEdit>();
    t1.setDocument(f.te.sharedDocument());
    CodeEditor c1(t1, cpp());
    auto s1 = std::make_shared<HostService>();
    c1.addService(s1);
    f.ctx.update(0);
    s1->publish({diag(1, 0, 3, "e")});
    REQUIRE(c1.diagnostics().size() == 1);
    const auto layer1 = t1.decorationLayer("diagnostics", 10);
    REQUIRE(t1.decorations(layer1).size() == 1);
    REQUIRE(t1.gutterMarker("diagnostics", 1));
    const auto gen1 = t1.spanGeneration();
    int later = 0;
    wb::ScopedConnection laterConn = f.te.document().reset.connect([&later] { ++later; });
    s0->throwOpen = true;
    CHECK_NOTHROW(f.te.setText("// a comment\n"));
    // Every later reset listener ran: the second view's TextEdit, Highlighter and editor.
    CHECK(later == 1);
    CHECK(t1.spanGeneration() != gen1);
    CHECK(t1.decorations(layer1).empty());
    CHECK(t1.gutterMarker("diagnostics", 1) == nullptr);
    CHECK(c1.diagnostics().empty());
    // The services' close and open run after the call: the throw surfaces from the update.
    CHECK(s0->closes == 0);
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    f.ctx.update(0);
    CHECK(s0->closes == 1);
    CHECK(s0->opens == 2);
    CHECK(s1->closes == 1);
    CHECK(s1->opens == 2);
    CHECK(s1->doc == c1.documentInfo());
    REQUIRE(c1.highlighter());  // it started over on the new text
    CHECK(wb::code::test::spansRight(t1, *c1.highlighter(), 0, 2));
}

TEST_CASE("an on-stale callback made stale by setText may edit") {
    CodeFixture f("int x;\n");
    CodeEditor ed(f.te, cpp());
    auto svc = std::make_shared<HostService>();
    ed.addService(svc);
    f.caret({0, 4});
    REQUIRE(ed.triggerCompletion());
    int ran = 0;
    svc->completionReplies[0].onStale([&] {
        ++ran;
        f.te.document().replace({{0, 0}, {0, 0}}, "// ");
    });
    CHECK_NOTHROW(f.te.setText("int y;\n"));
    CHECK(ran == 0);  // after the call
    CHECK_NOTHROW(f.ctx.update(0));
    CHECK(ran == 1);
    CHECK(f.te.document().lineText(0) == "// int y;");
    CHECK(svc->opens == 2);
    CHECK(svc->doc == ed.documentInfo());
}

TEST_CASE("a throwing on-stale callback or diagnosticsChanged during setText hides the reset from no listener") {
    CodeFixture f("int x;\n");
    CodeEditor ed(f.te, cpp());
    auto svc = std::make_shared<HostService>();
    ed.addService(svc);
    svc->publish({diag(0, 0, 3, "e")});
    int later = 0;
    wb::ScopedConnection laterConn = f.te.document().reset.connect([&later] { ++later; });
    SUBCASE("on-stale") {
        f.caret({0, 4});
        REQUIRE(ed.triggerCompletion());
        svc->completionReplies[0].onStale([] { throw std::runtime_error("cancel failed"); });
    }
    SUBCASE("diagnosticsChanged") {
        ed.onDiagnosticsChanged([] { throw std::runtime_error("handler"); });
    }
    CHECK_NOTHROW(f.te.setText("int y;\n"));
    CHECK(later == 1);
    CHECK(ed.diagnostics().empty());
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    // Every service was told even so.
    CHECK(svc->closes == 1);
    CHECK(svc->opens == 2);
    CHECK_NOTHROW(f.ctx.update(0));
}

TEST_CASE("a replacement noticed in a change runs the services after the edit call") {
    CodeFixture f("int x;\n");
    CodeEditor ed(f.te, cpp());
    auto svc = std::make_shared<ThrowingOpenClose>();
    ed.addService(svc);
    const auto old = f.te.sharedDocument();
    auto other = std::make_shared<wb::TextDocument>("int z;\n");
    f.te.setDocument(other);  // emits nothing: seen at the old document's next change
    int later = 0;
    wb::ScopedConnection laterConn = old->changed.connect([&later](const wb::TextChange&) { ++later; });
    svc->throwClose = true;
    CHECK_NOTHROW(old->replace({{0, 0}, {0, 0}}, "x"));
    CHECK(later == 1);
    CHECK(ed.documentInfo()->document == other);
    CHECK(svc->closes == 0);
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK(svc->closes == 1);
    CHECK(svc->opens == 2);
    CHECK(svc->doc->document == other);
}

TEST_CASE("a command after setText runs the owed reopen first") {
    CodeFixture f("int x;\n");
    CodeEditor ed(f.te, cpp());
    auto svc = std::make_shared<HostService>();
    ed.addService(svc);
    f.caret({0, 4});
    f.te.setText("int y;\n");
    f.te.setSelection({{0, 4}, {0, 4}});  // no update in between
    REQUIRE(ed.triggerCompletion());
    CHECK(svc->closes == 1);
    CHECK(svc->opens == 2);
    CHECK(svc->completions.back().doc == ed.documentInfo());
    CHECK(svc->completions.back().revision == f.te.document().revision());
    f.ctx.update(0);  // the posted job finds nothing owed
    CHECK(svc->opens == 2);
}
