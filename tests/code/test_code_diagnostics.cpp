#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "code_fixture.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/theme.hpp"

// CodeEditor's diagnostics: the "diagnostics" decoration layer and gutter column, merging across
// services, clamping, mapping through edits, nextDiagnostic and diagnosticsChanged.

namespace {

using wb::Key;
using wb::TextPosition;
using wb::TextRange;
using wb::code::CodeEditor;
using wb::code::CodeOptions;
using wb::code::cppLexer;
using wb::code::Diagnostic;
using wb::code::Severity;
using wb::code::test::CodeFixture;
using wb::code::test::HostService;

CodeOptions cpp() {
    CodeOptions o;
    o.uri = "file:///a.cpp";
    o.lexer = cppLexer();
    return o;
}

Diagnostic diag(TextRange r, Severity s, std::string msg, std::string source = {}, std::string code = {}) {
    return {r, s, std::move(msg), std::move(source), std::move(code)};
}

TextRange range(std::size_t l0, std::size_t c0, std::size_t l1, std::size_t c1) { return {{l0, c0}, {l1, c1}}; }

// The editor's diagnostics layer (found again at its priority, so the lookup does not change it).
std::vector<wb::TextDecoration> layer(wb::TextEdit& te) {
    const auto span = te.decorations(te.decorationLayer("diagnostics", 10));
    return {span.begin(), span.end()};
}

std::vector<TextRange> ranges(const std::vector<Diagnostic>& ds) {
    std::vector<TextRange> out;
    for (const Diagnostic& d : ds) out.push_back(d.range);
    return out;
}

std::vector<TextRange> ranges(const std::vector<wb::TextDecoration>& ds) {
    std::vector<TextRange> out;
    for (const wb::TextDecoration& d : ds) out.push_back(d.range);
    return out;
}

struct Setup {
    CodeFixture f;
    std::shared_ptr<HostService> svc = std::make_shared<HostService>();
    CodeEditor ed;
    int changed = 0;
    explicit Setup(std::string_view text) : f(text), ed(f.te, cpp()) {
        ed.addService(svc, 10);
        ed.onDiagnosticsChanged([this] { ++changed; });
    }
};

}  // namespace

TEST_CASE("diagnostics draw squiggles by severity with their tooltips") {
    Setup s("int a;\nint b;\nint value = 1;\nint c;\n");
    s.svc->publish({diag(range(2, 4, 2, 9), Severity::Error, "msg", "host", "E1"),
                    diag(range(0, 0, 0, 3), Severity::Hint, "h"),
                    diag(range(1, 4, 1, 5), Severity::Warning, "w", "lint"),
                    diag(range(3, 4, 3, 5), Severity::Information, "i", "", "I7")});
    CHECK(s.changed == 1);
    const auto ds = layer(s.f.te);
    REQUIRE(ds.size() == 4);
    for (const auto& d : ds) CHECK(d.kind == wb::DecorationKind::Squiggle);
    CHECK(ds[0].range == range(0, 0, 0, 3));
    CHECK(ds[0].cls == "hint");
    CHECK(ds[0].tooltip == "h");
    CHECK(ds[1].cls == "warning");
    CHECK(ds[1].tooltip == "w (lint)");
    CHECK(ds[2].range == range(2, 4, 2, 9));
    CHECK(ds[2].cls == "error");
    CHECK(ds[2].tooltip == "msg (host E1)");
    CHECK(ds[3].cls == "info");
    CHECK(ds[3].tooltip == "i (I7)");
    // The TextEdit answers the squiggle's tooltip over it.
    const auto at = s.f.te.decorationsAt({2, 5});
    REQUIRE_FALSE(at.empty());
    CHECK(at[0]->tooltip == "msg (host E1)");
    // diagnostics() is the merged list by start; diagnosticsAt the ones at a position.
    const auto all = s.ed.diagnostics();
    REQUIRE(all.size() == 4);
    CHECK(all[2] == diag(range(2, 4, 2, 9), Severity::Error, "msg", "host", "E1"));
    const auto here = s.ed.diagnosticsAt({2, 4});
    REQUIRE(here.size() == 1);
    CHECK(here[0].message == "msg");
    CHECK(s.ed.diagnosticsAt({2, 9}).empty());
    // A severity outside LSP's range counts as an error.
    s.svc->publish({diag(range(0, 0, 0, 1), static_cast<Severity>(9), "odd")});
    REQUIRE(layer(s.f.te).size() == 1);
    CHECK(layer(s.f.te)[0].cls == "error");
}

TEST_CASE("the gutter shows each line's most severe diagnostic") {
    Setup s("int a;\nint b = c;\nint d;\nint e;\n");
    s.svc->publish({diag(range(1, 4, 1, 5), Severity::Warning, "unused b"),
                    diag(range(1, 8, 1, 9), Severity::Error, "unknown c"),
                    diag(range(2, 4, 2, 5), Severity::Hint, "a hint"),
                    diag(range(3, 4, 3, 5), Severity::Information, "note")});
    CHECK(s.f.te.gutterMarker("diagnostics", 0) == nullptr);
    const wb::GutterMarker* m = s.f.te.gutterMarker("diagnostics", 1);
    REQUIRE(m);
    CHECK(m->cls == "error");
    CHECK(m->tooltip == "unused b\nunknown c");
    CHECK(s.f.te.gutterMarker("diagnostics", 2) == nullptr);  // hints get none
    REQUIRE(s.f.te.gutterMarker("diagnostics", 3));
    CHECK(s.f.te.gutterMarker("diagnostics", 3)->cls == "info");
    // A diagnostic across lines marks its start line.
    s.svc->publish({diag(range(2, 0, 3, 2), Severity::Warning, "span")});
    CHECK(s.f.te.gutterMarker("diagnostics", 1) == nullptr);
    REQUIRE(s.f.te.gutterMarker("diagnostics", 2));
    CHECK(s.f.te.gutterMarker("diagnostics", 2)->cls == "warning");
    CHECK(s.f.te.gutterMarker("diagnostics", 3) == nullptr);
    // The column is one line high.
    CHECK(s.f.te.gutterWidth() > s.f.te.lineHeight());  // the line numbers too
}

TEST_CASE("two services' diagnostics are merged and each replaces only its own") {
    Setup s("int a;\nint b;\nint c;\n");
    auto low = std::make_shared<HostService>();
    s.ed.addService(low, 0);
    s.svc->publish({diag(range(0, 4, 0, 5), Severity::Error, "high a"), diag(range(2, 4, 2, 5), Severity::Error, "high c")});
    low->publish({diag(range(0, 4, 0, 5), Severity::Warning, "low a"), diag(range(1, 4, 1, 5), Severity::Warning, "low b")});
    auto all = s.ed.diagnostics();
    REQUIRE(all.size() == 4);
    CHECK(all[0].message == "high a");  // the same start: the higher priority first
    CHECK(all[1].message == "low a");
    CHECK(all[2].message == "low b");
    CHECK(all[3].message == "high c");
    CHECK(layer(s.f.te).size() == 4);
    // An edit moves both services' diagnostics; a republish replaces only the publisher's.
    s.f.te.document().replace({{0, 0}, {0, 0}}, "// x\n");
    s.svc->publish({diag(range(3, 4, 3, 5), Severity::Error, "high c2")});
    all = s.ed.diagnostics();
    REQUIRE(all.size() == 3);
    CHECK(all[0].message == "low a");
    CHECK(all[0].range == range(1, 4, 1, 5));  // mapped, kept
    CHECK(all[1].message == "low b");
    CHECK(all[1].range == range(2, 4, 2, 5));
    CHECK(all[2].message == "high c2");
    CHECK(ranges(layer(s.f.te)) == ranges(all));
    // Removing a service drops its diagnostics (and says so).
    const int before = s.changed;
    CHECK(s.ed.removeService(*low));
    CHECK(s.changed == before + 1);
    all = s.ed.diagnostics();
    REQUIRE(all.size() == 1);
    CHECK(all[0].message == "high c2");
    CHECK(layer(s.f.te).size() == 1);
    CHECK(s.f.te.gutterMarker("diagnostics", 1) == nullptr);
}

TEST_CASE("ranges past the line or the document are clamped") {
    Setup s("int a;\n\xC3\xA9 = 1;\nx\n");
    s.svc->publish({diag(range(0, 4, 0, 500), Severity::Error, "past the line"),
                    diag(range(9, 0, 12, 3), Severity::Error, "past the document"),
                    diag(range(1, 5, 1, 1), Severity::Error, "reversed, inside a code point")});
    const auto all = s.ed.diagnostics();
    REQUIRE(all.size() == 3);
    CHECK(all[0].range == range(0, 4, 0, 6));
    CHECK(all[1].range == range(1, 0, 1, 5));  // the start moved back to the code point's start
    CHECK(all[2].range == TextRange{s.f.te.document().endPosition(), s.f.te.document().endPosition()});
    CHECK(ranges(layer(s.f.te)) == ranges(all));
    // The clamped list again is no change.
    const int before = s.changed;
    s.svc->publish({diag(range(0, 4, 0, 6), Severity::Error, "past the line"),
                    diag(range(9, 0, 12, 3), Severity::Error, "past the document"),
                    diag(range(1, 0, 1, 5), Severity::Error, "reversed, inside a code point")});
    CHECK(s.changed == before);
}

TEST_CASE("diagnostics move with edits and diagnostics() reads them back mapped") {
    Setup s("int a;\nint value;\nint c;\n");
    s.svc->publish({diag(range(1, 4, 1, 9), Severity::Error, "e"), diag(range(0, 0, 2, 3), Severity::Hint, "wide")});
    auto& doc = s.f.te.document();
    auto check = [&s] { CHECK(ranges(layer(s.f.te)) == ranges(s.ed.diagnostics())); };
    // A line inserted above moves it down; the gutter marker moves with it.
    doc.replace({{0, 0}, {0, 0}}, "// x\n");
    CHECK(s.ed.diagnostics()[1].range == range(2, 4, 2, 9));
    CHECK(s.ed.diagnostics()[0].range == range(1, 0, 3, 3));
    REQUIRE(s.f.te.gutterMarker("diagnostics", 2));
    check();
    // An insertion at the start stays outside; one inside grows it; one at the end stays outside.
    doc.replace({{2, 4}, {2, 4}}, "my_");
    CHECK(s.ed.diagnostics()[1].range == range(2, 7, 2, 12));
    doc.replace({{2, 9}, {2, 9}}, "XY");
    CHECK(s.ed.diagnostics()[1].range == range(2, 7, 2, 14));
    doc.replace({{2, 14}, {2, 14}}, "_z");
    CHECK(s.ed.diagnostics()[1].range == range(2, 7, 2, 14));
    check();
    // Typing through the TextEdit maps it too.
    s.f.caret({2, 0});
    s.f.type("u");
    CHECK(s.ed.diagnostics()[1].range == range(2, 8, 2, 15));
    check();
    // Deleting the whole range leaves it empty at the cut; diagnosticsAt finds it there.
    doc.replace({{2, 8}, {2, 15}}, "");
    CHECK(s.ed.diagnostics()[1].range == range(2, 8, 2, 8));
    REQUIRE(s.ed.diagnosticsAt({2, 8}).size() == 2);
    check();
    // Joining lines maps the multi-line one's end.
    doc.replace({{0, 4}, {1, 0}}, "");
    CHECK(s.ed.diagnostics()[0].range == range(0, 4, 2, 3));
    check();
    // A multi-caret edit (several changes in one call).
    std::vector<wb::TextReplace> edits{{range(0, 0, 0, 0), "A"}, {range(1, 0, 1, 0), "B"}, {range(2, 0, 2, 0), "C"}};
    doc.applyEdits(edits);
    CHECK(s.ed.diagnostics()[1].range == range(1, 9, 1, 9));
    check();
}

TEST_CASE("nextDiagnostic wraps and reveals") {
    std::string text;
    for (int i = 0; i < 60; ++i) text += "int v" + std::to_string(i) + ";\n";
    Setup s(text);
    CHECK_FALSE(s.ed.nextDiagnostic());  // none yet
    s.svc->publish({diag(range(40, 2, 40, 3), Severity::Error, "far"), diag(range(1, 4, 1, 6), Severity::Error, "a"),
                    diag(range(3, 0, 3, 1), Severity::Warning, "b")});
    s.f.caret({0, 0});
    CHECK(s.ed.nextDiagnostic());
    CHECK(s.f.te.caret() == TextPosition{1, 4});
    CHECK(s.f.te.selections().size() == 1);
    CHECK(s.f.te.selections()[0].empty());
    CHECK(s.ed.nextDiagnostic());
    CHECK(s.f.te.caret() == TextPosition{3, 0});
    CHECK(s.ed.nextDiagnostic());
    CHECK(s.f.te.caret() == TextPosition{40, 2});
    s.f.ctx.update(0);
    const auto [first, last] = s.f.te.visibleLines();
    CHECK(first <= 40);
    CHECK(40 < last);
    CHECK(s.ed.nextDiagnostic());  // wraps
    CHECK(s.f.te.caret() == TextPosition{1, 4});
    CHECK(s.ed.nextDiagnostic(false));  // wraps back
    CHECK(s.f.te.caret() == TextPosition{40, 2});
    CHECK(s.ed.nextDiagnostic(false));
    CHECK(s.f.te.caret() == TextPosition{3, 0});
    // From inside a diagnostic, previous goes to its own start.
    s.f.caret({1, 5});
    CHECK(s.ed.nextDiagnostic(false));
    CHECK(s.f.te.caret() == TextPosition{1, 4});

    SUBCASE("F8 and Shift+F8") {
        s.f.caret({2, 0});
        s.f.key(Key::F8);
        CHECK(s.f.te.caret() == TextPosition{3, 0});
        s.f.key(Key::F8);
        CHECK(s.f.te.caret() == TextPosition{40, 2});
        const auto [f0, l0] = s.f.te.visibleLines();
        CHECK(f0 <= 40);
        CHECK(40 < l0);
        s.f.key(Key::F8, {.shift = true});
        CHECK(s.f.te.caret() == TextPosition{3, 0});
        s.f.key(Key::F8, {.shift = true});
        CHECK(s.f.te.caret() == TextPosition{1, 4});
        // With a modifier it is not ours.
        s.f.key(Key::F8, {.ctrl = true});
        CHECK(s.f.te.caret() == TextPosition{1, 4});
    }
    SUBCASE("without diagnostics F8 does nothing") {
        s.svc->publish({});
        s.f.caret({2, 0});
        s.f.key(Key::F8);
        CHECK(s.f.te.caret() == TextPosition{2, 0});
        CHECK_FALSE(s.ed.nextDiagnostic());
    }
}

TEST_CASE("diagnosticsChanged fires once per changing publish") {
    Setup s("int a;\nint b;\n");
    const std::vector<Diagnostic> one{diag(range(0, 4, 0, 5), Severity::Error, "a")};
    s.svc->publish(one);
    CHECK(s.changed == 1);
    s.svc->publish(one);  // the same: no change
    CHECK(s.changed == 1);
    s.svc->publish({diag(range(0, 4, 0, 5), Severity::Warning, "a")});
    CHECK(s.changed == 2);
    s.svc->publish({});
    CHECK(s.changed == 3);
    s.svc->publish({});
    CHECK(s.changed == 3);
    // A second service.
    auto other = std::make_shared<HostService>();
    other->publishOnOpen = std::vector<Diagnostic>{diag(range(1, 0, 1, 3), Severity::Error, "b")};
    s.ed.addService(other);  // a command: its open publishes synchronously
    CHECK(s.changed == 4);
    CHECK(s.ed.diagnostics().size() == 1);
    // Removing a service without diagnostics changes nothing.
    auto quiet = std::make_shared<HostService>();
    s.ed.addService(quiet);
    CHECK(s.ed.removeService(*quiet));
    CHECK(s.changed == 4);
    // setText drops them: one change, then the services are open again on the new text.
    s.f.te.setText("x\n");
    CHECK(s.changed == 6);  // dropped, then other's open published again
    CHECK(s.ed.diagnostics().size() == 1);
    // A handler that removes the publisher is safe.
    s.ed.onDiagnosticsChanged([&s, &other] { s.ed.removeService(*other); });
    other->publish({});
    CHECK(other->closes == 2);
    CHECK(s.ed.diagnostics().empty());
}

TEST_CASE("a handler destroying the editor from a publish is safe") {
    CodeFixture f("int a;\n");
    auto svc = std::make_shared<HostService>();
    auto ed = std::make_unique<CodeEditor>(f.te, cpp());
    ed->addService(svc);
    ed->onDiagnosticsChanged([&ed] { ed.reset(); });
    svc->publish({diag(range(0, 0, 0, 3), Severity::Error, "x")});
    CHECK(ed == nullptr);
    CHECK(svc->closes == 1);
    CHECK(f.te.decorations(f.te.decorationLayer("diagnostics", 10)).empty());
}

TEST_CASE("a publish while the document closes is dropped") {
    // The sink is valid until close returns, but what it publishes then is for a document going.
    struct Closing : HostService {
        wb::code::DiagnosticSink* sink = nullptr;
        void open(const std::shared_ptr<const wb::code::DocumentInfo>& d, wb::code::DiagnosticSink& s) override {
            HostService::open(d, s);
            sink = &s;
        }
        void close(const wb::code::DocumentInfo& d) override {
            sink->publish({diag(range(0, 0, 0, 1), Severity::Error, "late")});
            HostService::close(d);
        }
    };
    CodeFixture f("int a;\n");
    auto svc = std::make_shared<Closing>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    int changed = 0;
    ed.onDiagnosticsChanged([&changed] { ++changed; });
    f.te.setText("int b;\n");
    CHECK(svc->closes == 1);
    CHECK(ed.diagnostics().empty());
    CHECK(changed == 0);
    CHECK(ed.removeService(*svc));
    CHECK(ed.diagnostics().empty());
    CHECK(changed == 0);
}

TEST_CASE("the gutter column follows the line height") {
    Setup s("int a;\nint b;\n");
    s.svc->publish({diag(range(1, 4, 1, 5), Severity::Error, "e")});
    const float lh = s.f.te.lineHeight();
    const float width = s.f.te.gutterWidth();
    auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
    s.f.ctx.setTheme(th);
    th->rule({"TextEdit", "code"}, {.fontSize = 28});
    s.f.ctx.update(0);
    s.f.ctx.update(0);
    REQUIRE(s.f.te.lineHeight() > lh);
    // The column grew by the line height's growth (the line numbers grew with the font too).
    CHECK(s.f.te.gutterWidth() > width + (s.f.te.lineHeight() - lh) - 0.01f);
    REQUIRE(s.f.te.gutterMarker("diagnostics", 1));  // the markers are set again
    CHECK(s.f.te.gutterMarker("diagnostics", 1)->cls == "error");
}
