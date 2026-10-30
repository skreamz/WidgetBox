#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <random>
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
    CHECK(s.changed == 4);  // after the call
    CHECK(s.ed.diagnostics().empty());
    s.f.ctx.update(0);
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
            sink->publish({diag(range(0, 0, 0, 1), Severity::Error, "late")}, d.document->revision());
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
    f.ctx.update(0);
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

// ---- Task 7 review: markers from the records, revisioned publishes, changes in flight ----------

namespace {

// line -> (class, tooltip): the most severe diagnostic per start line, hints alone none.
std::map<std::size_t, std::pair<std::string, std::string>> expectedMarkers(const std::vector<Diagnostic>& ds) {
    std::map<std::size_t, std::pair<int, std::string>> m;
    for (const Diagnostic& d : ds) {
        auto& e = m.try_emplace(d.range.start.line, 5, std::string()).first->second;
        e.first = std::min(e.first, static_cast<int>(d.severity));
        if (!e.second.empty()) e.second += '\n';
        e.second += d.message;
    }
    const char* names[] = {"", "error", "warning", "info"};
    std::map<std::size_t, std::pair<std::string, std::string>> out;
    for (const auto& [line, e] : m)
        if (e.first <= 3) out[line] = {names[e.first], e.second};
    return out;
}

std::map<std::size_t, std::pair<std::string, std::string>> shownMarkers(wb::TextEdit& te) {
    std::map<std::size_t, std::pair<std::string, std::string>> out;
    for (std::size_t line = 0; line < te.document().lineCount(); ++line)
        if (const wb::GutterMarker* m = te.gutterMarker("diagnostics", line)) out[line] = {m->cls, m->tooltip};
    return out;
}

}  // namespace

TEST_CASE("markers follow the diagnostics after Enter inside a line and a join") {
    Setup s("int a = x;\nint bad = c;\nint d;\n");
    s.svc->publish({diag(range(0, 8, 0, 9), Severity::Warning, "w"), diag(range(1, 10, 1, 11), Severity::Error, "e")});
    auto& doc = s.f.te.document();
    doc.replace({{1, 4}, {1, 4}}, "\n");  // the error moves to line 2; a breakpoint would stay
    CHECK(s.ed.diagnostics()[1].range.start.line == 2);
    CHECK(s.f.te.gutterMarker("diagnostics", 1) == nullptr);
    REQUIRE(s.f.te.gutterMarker("diagnostics", 2));
    CHECK(s.f.te.gutterMarker("diagnostics", 2)->cls == "error");
    doc.replace({{1, 4}, {2, 0}}, "");  // undo the split by hand
    doc.replace({{0, 10}, {1, 0}}, "");  // join: the warning's line takes the error
    REQUIRE(s.f.te.gutterMarker("diagnostics", 0));
    CHECK(s.f.te.gutterMarker("diagnostics", 0)->cls == "error");
    CHECK(s.f.te.gutterMarker("diagnostics", 0)->tooltip == "w\ne");
    CHECK(shownMarkers(s.f.te) == expectedMarkers(s.ed.diagnostics()));
}

TEST_CASE("markers and squiggles match the diagnostics after random edits") {
    std::mt19937 rng(12345);
    int layerMismatches = 0, markerMismatches = 0;
    for (int round = 0; round < 12; ++round) {
        std::string text;
        for (int i = 0; i < 30; ++i) text += "int value" + std::to_string(i) + " = " + std::to_string(i * 7) + ";\n";
        CodeFixture f(text, {600, 800});
        CodeEditor ed(f.te, cpp());
        auto a = std::make_shared<HostService>();
        auto b = std::make_shared<HostService>();
        ed.addService(a, 10);
        ed.addService(b, 0);
        auto& doc = f.te.document();
        auto randomDiagnostics = [&](int n) {
            std::vector<Diagnostic> v;
            for (int i = 0; i < n; ++i) {
                const std::size_t l0 = rng() % doc.lineCount();
                std::size_t c0 = rng() % (doc.lineLength(l0) + 1);
                const std::size_t l1 = rng() % 4 == 0 ? std::min(doc.lineCount() - 1, l0 + rng() % 3) : l0;
                std::size_t c1 = rng() % (doc.lineLength(l1) + 1);
                if (l1 == l0 && c1 < c0) std::swap(c0, c1);
                v.push_back(diag({{l0, c0}, {l1, c1}}, static_cast<Severity>(1 + rng() % 4), "m" + std::to_string(i)));
            }
            return v;
        };
        a->publish(randomDiagnostics(8));
        b->publish(randomDiagnostics(8));
        for (int step = 0; step < 30; ++step) {
            auto rp = [&] {
                const std::size_t l = rng() % doc.lineCount();
                return TextPosition{l, rng() % (doc.lineLength(l) + 1)};
            };
            switch (rng() % 8) {
                case 0: {
                    const TextPosition p = rp();
                    doc.replace({p, p}, rng() % 2 ? "x" : "\n");
                    break;
                }
                case 1: {
                    TextPosition p = rp(), q = rp();
                    if (q < p) std::swap(p, q);
                    doc.replace({p, q}, rng() % 2 ? "" : "AB\nC");
                    break;
                }
                case 2: {
                    const std::size_t l = 1 + rng() % (doc.lineCount() - 1);
                    doc.replace({{l - 1, doc.lineLength(l - 1)}, {l, 0}}, "");
                    break;
                }
                case 3: {  // typing at three carets through the TextEdit
                    std::vector<wb::TextSelection> sels;
                    const std::size_t base = rng() % (doc.lineCount() - 4);
                    for (std::size_t k = 0; k < 3; ++k) {
                        const TextPosition p{base + k, std::min<std::size_t>(rng() % 6, doc.lineLength(base + k))};
                        sels.push_back({p, p});
                    }
                    f.te.focus();
                    f.te.setSelections(sels, 0);
                    f.type("q");
                    if (rng() % 2) f.key(Key::Enter);
                    if (rng() % 2) f.key(Key::Backspace);
                    break;
                }
                case 4: f.te.undo(); break;
                case 5: f.te.redo(); break;
                case 6: (rng() % 2 ? a : b)->publish(randomDiagnostics(5)); break;
                default: {
                    TextPosition p = rp(), q = rp();
                    if (q < p) std::swap(p, q);
                    if (p.line != q.line) doc.applyEdits(std::vector<wb::TextReplace>{{{q, q}, "Z"}, {{p, p}, "Y\n"}});
                }
            }
            f.ctx.update(0);
            const auto ds = ed.diagnostics();
            // As sets: ties at one start are ordered by priority in diagnostics(), stably in the layer.
            auto shown = ranges(layer(f.te)), want = ranges(ds);
            auto less = [](const TextRange& x, const TextRange& y) {
                return x.start != y.start ? x.start < y.start : x.end < y.end;
            };
            std::sort(shown.begin(), shown.end(), less);
            std::sort(want.begin(), want.end(), less);
            if (shown != want) ++layerMismatches;
            if (shownMarkers(f.te) != expectedMarkers(ds)) ++markerMismatches;
        }
        CHECK(a->opens == 1);  // no edit is taken for a replacement
        CHECK(b->opens == 1);
    }
    CHECK(layerMismatches == 0);
    CHECK(markerMismatches == 0);
}

TEST_CASE("a publish for an older revision is mapped forward through the changes since") {
    Setup s("int a;\nint b;\nint c;\n");
    auto& doc = s.f.te.document();
    const std::uint64_t computedAt = doc.revision();
    doc.replace({{0, 0}, {0, 0}}, "// one\n");
    doc.replace({{2, 0}, {2, 0}}, "  ");  // inside line "int b;" (now line 2), before the range
    s.svc->publish({diag(range(1, 4, 1, 5), Severity::Error, "b")}, computedAt);
    REQUIRE(s.ed.diagnostics().size() == 1);
    CHECK(s.ed.diagnostics()[0].range == range(2, 6, 2, 7));
    CHECK(s.changed == 1);
    // As recent as the document: as given.
    s.svc->publish({diag(range(3, 4, 3, 5), Severity::Error, "c")}, doc.revision());
    CHECK(s.ed.diagnostics()[0].range == range(3, 4, 3, 5));
}

TEST_CASE("a publish older than the change log or the document's opening is dropped") {
    Setup s("int a;\n");
    auto& doc = s.f.te.document();
    s.svc->publish({diag(range(0, 0, 0, 3), Severity::Error, "kept")});
    const std::uint64_t old = doc.revision();
    for (std::size_t i = 0; i < wb::code::DiagnosticSink::kMaxRevisionLag; ++i) doc.replace({{0, 0}, {0, 0}}, " ");
    s.svc->publish({diag(range(0, 0, 0, 1), Severity::Warning, "at the log's edge")}, old);
    REQUIRE(s.ed.diagnostics().size() == 1);
    CHECK(s.ed.diagnostics()[0].message == "at the log's edge");
    const std::uint64_t older = doc.revision();
    for (std::size_t i = 0; i <= wb::code::DiagnosticSink::kMaxRevisionLag; ++i) doc.replace({{0, 0}, {0, 0}}, " ");
    const int before = s.changed;
    s.svc->publish({diag(range(0, 0, 0, 1), Severity::Error, "too old")}, older);
    CHECK(s.changed == before);
    CHECK(s.ed.diagnostics()[0].message == "at the log's edge");
    // A revision past the document's: dropped.
    s.svc->publish({diag(range(0, 0, 0, 1), Severity::Error, "future")}, doc.revision() + 5);
    CHECK(s.ed.diagnostics()[0].message == "at the log's edge");
    // From before the document was opened again (setText): dropped.
    const std::uint64_t beforeReset = doc.revision();
    s.f.te.setText("int z;\n");
    s.svc->publish({diag(range(0, 0, 0, 1), Severity::Error, "old text")}, beforeReset);
    CHECK(s.ed.diagnostics().empty());
}

TEST_CASE("a publish from a changed handler that runs before the editor's is applied once it is seen") {
    CodeFixture f("int a;\nint b;\n");
    CodeEditor* edp = nullptr;
    auto svc = std::make_shared<HostService>();
    int fromHandler = 0;
    bool once = false;  // publish at one change only
    // Connected before the CodeEditor's own handler; publishes at "b;" in the text as it is now.
    wb::ScopedConnection conn = f.te.document().changed.connect([&](const wb::TextChange&) {
        if (!edp || (once && fromHandler > 0)) return;
        ++fromHandler;
        const wb::TextDocument& d = f.te.document();
        for (std::size_t l = 0; l < d.lineCount(); ++l)
            if (d.lineText(l) == "int b;") svc->publish({diag(range(l, 4, l, 5), Severity::Warning, "lint")});
    });
    CodeEditor ed(f.te, cpp());
    edp = &ed;
    ed.addService(svc);
    f.te.document().replace({{0, 0}, {0, 0}}, "x");
    CHECK(fromHandler == 1);
    CHECK(svc->opens == 1);
    CHECK(svc->closes == 0);
    REQUIRE(ed.diagnostics().size() == 1);
    CHECK(ed.diagnostics()[0].range == range(1, 4, 1, 5));
    // A multi-change call: published at its first change only, mapped through the second.
    fromHandler = 0;
    once = true;
    f.te.document().applyEdits(std::vector<wb::TextReplace>{{range(0, 0, 0, 0), "\n"}, {range(1, 0, 1, 0), "\n"}});
    CHECK(fromHandler == 1);
    CHECK(svc->opens == 1);
    REQUIRE(ed.diagnostics().size() == 1);
    CHECK(f.te.document().lineText(3) == "int b;");
    CHECK(ed.diagnostics()[0].range == range(3, 4, 3, 5));
    CHECK(shownMarkers(f.te) == expectedMarkers(ed.diagnostics()));
}

TEST_CASE("two editors on one document with a service publishing as the text changes") {
    // One service per document, publishing into every editor's sink from the first changed handler
    // it connected: the second editor gets the publish before its own changed handler runs.
    struct Linter : wb::code::LanguageService {
        std::vector<wb::code::DiagnosticSink*> sinks;
        std::shared_ptr<wb::TextDocument> doc;
        wb::ScopedConnection conn;
        int opens = 0, closes = 0;
        std::string_view name() const override { return "lint"; }
        unsigned features() const override { return wb::code::FeatureDiagnostics; }
        void open(const std::shared_ptr<const wb::code::DocumentInfo>& d, wb::code::DiagnosticSink& s) override {
            ++opens;
            sinks.push_back(&s);
            if (!doc) {
                doc = d->document;
                conn = doc->changed.connect([this](const wb::TextChange& c) {
                    if (c.remaining == 0) lint();
                });
            }
            lint();
        }
        void close(const wb::code::DocumentInfo&) override { ++closes; }
        // An error on every line holding "bad".
        void lint() {
            std::vector<Diagnostic> v;
            for (std::size_t l = 0; l < doc->lineCount(); ++l) {
                const std::string text = doc->lineText(l);
                if (const auto at = text.find("bad"); at != std::string::npos)
                    v.push_back(diag(range(l, at, l, at + 3), Severity::Error, "bad"));
            }
            for (wb::code::DiagnosticSink* s : sinks) s->publish(v, doc->revision());
        }
    };
    CodeFixture f("int a;\nint bad;\n");
    auto linter = std::make_shared<Linter>();
    CodeEditor ed1(f.te, cpp());
    ed1.addService(linter);
    wb::TextEdit& te2 = f.win.root().add<wb::TextEdit>();
    te2.setDocument(f.te.sharedDocument());
    CodeEditor ed2(te2, cpp());
    ed2.addService(linter);
    CHECK(linter->opens == 2);
    REQUIRE(ed2.diagnostics().size() == 1);
    f.te.document().replace({{0, 0}, {0, 0}}, "bad\n");
    f.ctx.update(0);
    f.te.document().replace({{2, 0}, {2, 0}}, "x");
    f.ctx.update(0);
    CHECK(linter->opens == 2);
    CHECK(linter->closes == 0);
    for (CodeEditor* ed : {&ed1, &ed2}) {
        const auto ds = ed->diagnostics();
        REQUIRE(ds.size() == 2);
        CHECK(ds[0].range == range(0, 0, 0, 3));
        CHECK(ds[1].range == range(2, 5, 2, 8));
    }
    CHECK(shownMarkers(te2) == expectedMarkers(ed2.diagnostics()));
}

TEST_CASE("a publish for an older revision made while an edit is in flight is drawn where its text went") {
    CodeFixture f("int a;\nint b;\nint c;\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor* edp = nullptr;
    std::uint64_t old = 0;
    // Connected before the editor's handler: publishes, for the revision before the edit, an error
    // at "c" (line 2 then).
    wb::ScopedConnection conn = f.te.document().changed.connect([&](const wb::TextChange& c) {
        if (edp && c.remaining == 0) svc->publish({diag(range(2, 4, 2, 5), Severity::Error, "e")}, old);
    });
    CodeEditor ed(f.te, cpp());
    edp = &ed;
    ed.addService(svc);
    old = f.te.document().revision();
    f.te.document().replace({{0, 0}, {0, 0}}, "// x\n");
    const auto ds = ed.diagnostics();
    REQUIRE(ds.size() == 1);
    CHECK(ds[0].range == range(3, 4, 3, 5));
    CHECK(ranges(layer(f.te)) == ranges(ds));  // the squiggle is where the record is
    CHECK(ed.diagnosticsAt({3, 4}).size() == 1);
    CHECK(ed.diagnosticsAt({2, 4}).empty());
    REQUIRE(f.te.gutterMarker("diagnostics", 3));
    CHECK(f.te.gutterMarker("diagnostics", 2) == nullptr);
    f.caret({0, 0});
    f.key(Key::F8);
    CHECK(f.te.caret() == TextPosition{3, 4});
    CHECK(svc->opens == 1);
    // One that removes lines: {2,4} was "b" in "int b;" before it; it is mapped (then normalised),
    // not clamped against the shortened document first.
    old = f.te.document().revision();
    f.te.document().replace({{0, 0}, {2, 0}}, "");
    const auto after = ed.diagnostics();
    REQUIRE(after.size() == 1);
    CHECK(f.te.document().lineText(0) == "int b;");
    CHECK(after[0].range == range(0, 4, 0, 5));
    CHECK(ranges(layer(f.te)) == ranges(after));
    CHECK(svc->opens == 1);
}
