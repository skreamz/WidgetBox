// Counted budgets with the whole code module loaded (design §4: "Typing in TextEdit (with the code
// module's highlighting on) lags on a 10k-line file, or completion stalls the UI thread"), counted
// as 2e-2's test_text_hooks_perf.cpp: every bound is a count of work (TextEditStats, font provider
// calls, lines lexed, CodeEditor::Stats), never a time.
//
// The load: a 10 000-line C++ file in a TextEdit filling a 600 x 800 window over a counting
// MonoTestFont, a CodeEditor with every option on (highlighting, pairing, auto-indent, line
// commands, line numbers, indentation folding, the diagnostics gutter), a HostService offering
// every feature and answering from inside each request, and 2 000 diagnostics it published (one
// every 5 lines; every 200th spans two lines).

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "code_fixture.hpp"
#include "highlight_fixture.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::TextEdit;
using wb::TextPosition;
using wb::code::CodeEditor;
using wb::code::CompletionItem;
using wb::code::Diagnostic;
using wb::code::Severity;
using wb::code::test::HostService;

constexpr std::size_t kLines = 10000;
constexpr std::size_t kDiagnostics = 2000;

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
};

// One diagnostic every 5 lines, columns 4-7; every 200th spans into the next line. Severities
// cycle through Error, Warning, Information and Hint.
std::vector<Diagnostic> diagnosticsLoad() {
    std::vector<Diagnostic> out;
    out.reserve(kDiagnostics);
    for (std::size_t i = 0; i < kDiagnostics; ++i) {
        const std::size_t line = 5 * i;
        Diagnostic d;
        d.range = i % 200 == 0 ? wb::TextRange{{line, 0}, {line + 1, 2}} : wb::TextRange{{line, 4}, {line, 7}};
        d.severity = static_cast<Severity>(1 + i % 4);
        d.message = "problem " + std::to_string(i);
        out.push_back(std::move(d));
    }
    return out;
}

// The lines holding a diagnostic's start that get a marker (not hints alone).
std::size_t markedLines(const std::vector<Diagnostic>& ds) {
    std::set<std::size_t> lines;
    for (const Diagnostic& d : ds)
        if (d.severity != Severity::Hint) lines.insert(d.range.start.line);
    return lines.size();
}

std::vector<CompletionItem> items(const std::vector<std::string>& labels) {
    std::vector<CompletionItem> out;
    for (const std::string& l : labels) out.push_back(CompletionItem{.label = l});
    return out;
}

// The whole module loaded.
struct Loaded {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    CountingFont* font;
    wb::Window& win;
    TextEdit& te;
    std::shared_ptr<HostService> service;
    std::unique_ptr<CodeEditor> ed;

    // `withService`: the synchronous HostService with every feature (else none: the diagnostics
    // come from a service offering only them).
    explicit Loaded(std::vector<CompletionItem> answer = {}, bool withService = true)
        : font(install(ctx)),
          win(ctx.createWindow({.size{600, 800}})),
          te(win.root().add<wb::Column>().add<TextEdit>()) {
        ctx.setPlatform(&platform);
        te.setText(wb::code::test::cLines(kLines));
        te.layout().stretch = 1;
        ctx.update(0);
        ed = std::make_unique<CodeEditor>(
            te, wb::code::CodeOptions{.uri = "file:///perf.cpp", .lexer = wb::code::cppLexer()});
        for (int i = 0; i < 100 && !ed->highlighter()->complete(); ++i) ctx.update(0);
        REQUIRE(ed->highlighter()->complete());
        service = std::make_shared<HostService>();
        if (withService) {
            service->synchronous = true;
            service->syncCompletion.items = std::move(answer);
        } else {
            service->featureSet = wb::code::FeatureDiagnostics;
        }
        ed->addService(service);
        service->publish(diagnosticsLoad());
        REQUIRE(ed->diagnostics().size() == kDiagnostics);
        frame();
    }
    static CountingFont* install(wb::Context& c) {
        auto f = std::make_unique<CountingFont>();
        CountingFont* raw = f.get();
        c.setFontProvider(std::move(f));
        return raw;
    }
    void reset() {
        te.resetStats();
        ed->resetStats();
        ed->highlighter()->resetStats();
        font->shapes = font->measures = font->stops = 0;
    }
    void frame() {
        ctx.update(0);
        ctx.paintWindow(win);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        frame();
    }
    // Line `line` replaced by `text`, the caret at its end, the line at the top of the view.
    TextPosition typeAtEndOf(std::size_t line, std::string_view text) {
        te.document().replace({{line, 0}, {line, te.document().lineLength(line)}}, text);
        const TextPosition at{line, te.document().lineLength(line)};
        te.focus();
        te.setSelection({at, at});
        te.revealPosition(at);
        frame();
        const auto top = te.rectAt({line, 0});
        REQUIRE(top);
        te.setScrollOffset({0, te.scrollOffset().y + top->y - 6});
        frame();
        return at;
    }
    // The diagnostics' decorations on `line`, plus every one spanning lines (TextEdit may visit
    // those that may meet a change).
    std::size_t decorationsNear(std::size_t line) const {
        std::size_t n = 0;
        for (const Diagnostic& d : ed->diagnostics())
            if ((d.range.start.line <= line && line <= d.range.end.line) || d.range.start.line != d.range.end.line)
                ++n;
        return n;
    }
};

// Per-keystroke work, for comparing two runs.
struct KeyCost {
    wb::TextEditStats te;
    std::uint64_t fontCalls = 0, linesLexed = 0, bytesLexed = 0;
};

bool sameCost(const KeyCost& a, const KeyCost& b) {
    const wb::TextEditStats& x = a.te;
    const wb::TextEditStats& y = b.te;
    return x.linesLaidOut == y.linesLaidOut && x.segmentsShaped == y.segmentsShaped &&
           x.wrapLinesMeasured == y.wrapLinesMeasured && x.textBytesRead == y.textBytesRead &&
           x.spansMapped == y.spansMapped && x.decorationsMapped == y.decorationsMapped &&
           x.decorationsPainted == y.decorationsPainted && x.markersMapped == y.markersMapped &&
           x.foldsMapped == y.foldsMapped && x.lineEntriesMoved == y.lineEntriesMoved &&
           x.linesSearched == y.linesSearched && a.fontCalls == b.fontCalls && a.linesLexed == b.linesLexed &&
           a.bytesLexed == b.bytesLexed;
}

}  // namespace

TEST_CASE("typing with the code editor installed costs the visible rows and the re-lexed lines") {
    // The service answers every completion request at once, with items the typed q's never match
    // (the list stays hidden; the session filters them on every key).
    const std::vector<CompletionItem> answer = items({"alpha", "beta", "gamma", "delta", "epsilon"});
    Loaded f(answer);
    const std::size_t line = 5000;
    const TextPosition at = f.typeAtEndOf(line, "    int value = ");
    REQUIRE_FALSE(f.te.isLineHidden(line));
    const std::size_t decorations = f.decorationsNear(line);
    for (int k = 0; k < 100; ++k) {
        CAPTURE(k);
        f.reset();
        f.type("q");
        const wb::TextEditStats& s = f.te.stats();
        CHECK(s.linesLaidOut <= 1);
        // The typed line's segment shaped again and its caret stops (2e-2's bound).
        CHECK(f.font->calls() <= 2);
        CHECK(f.ed->highlighter()->stats().linesLexed <= 1);
        CHECK(f.ed->stats().completionItemsScored <= answer.size());
        CHECK(s.decorationsMapped <= decorations);
        CHECK(s.markersMapped <= 1);
        // The markers of the one changed line only, never the 1 500 others.
        CHECK(f.ed->stats().markersSet <= 1);
        CHECK(f.ed->stats().diagnosticsPushed == 0);
        CHECK(s.lineEntriesMoved == 0);
        CHECK(s.linesSearched == 0);
        CHECK_FALSE(f.ed->completionOpen());
    }
    // The first q asked; the rest filtered the answer locally.
    CHECK(f.service->completions.size() == 1);
    CHECK(f.te.caret() == TextPosition{line, at.column + 100});
    CHECK(f.ed->diagnostics().size() == kDiagnostics);
}

TEST_CASE("typing with the completion list open costs the same") {
    // 130 words: "qz", "qqz", ... (130 q's then z), so each typed q narrows the list by one.
    std::vector<std::string> words;
    for (std::size_t n = 1; n <= 130; ++n) words.push_back(std::string(n, 'q') + "z");
    const std::vector<CompletionItem> answer = items(words);
    Loaded f(answer);
    const std::size_t line = 5000;
    f.typeAtEndOf(line, "    int value = ");
    const std::size_t decorations = f.decorationsNear(line);
    // The list's rows in view (kCompletionRows, plus one partly shown); its detail Label is
    // hidden (the items have none).
    const std::uint64_t listRows = CodeEditor::kCompletionRows + 1;
    for (int k = 0; k < 100; ++k) {
        CAPTURE(k);
        f.reset();
        f.type("q");
        REQUIRE(f.ed->completionOpen());
        CHECK(f.ed->completionLabels().size() == 130 - static_cast<std::size_t>(k));
        const wb::TextEditStats& s = f.te.stats();
        CHECK(s.linesLaidOut <= 1);
        CHECK(f.ed->highlighter()->stats().linesLexed <= 1);
        CHECK(f.ed->stats().completionItemsScored <= answer.size());
        // The typed line (its segment and caret stops) and the list's rows in view.
        CHECK(f.font->calls() <= 2 + listRows);
        CHECK(s.decorationsMapped <= decorations);
        CHECK(f.ed->stats().markersSet <= 1);
    }
    CHECK(f.service->completions.size() == 1);
}

TEST_CASE("a service that never replies leaves typing unchanged in cost") {
    // The anti-goal "completion stalls the UI thread": requests are made and nothing waits for
    // them. Two editors take the same keystrokes, one with no service answering requests (its
    // diagnostics come from a service offering only them), one with a second service that offers
    // completion, hover and signature help and never replies. Every few keys the pointer rests
    // on the line in both (a hover request to the silent service), and the next key ends that
    // hover. Every keystroke costs both the same.
    Loaded quiet({}, false);
    Loaded silent({}, false);
    auto never = std::make_shared<HostService>();
    never->serviceName = "never";
    never->featureSet = wb::code::FeatureCompletion | wb::code::FeatureSignatureHelp | wb::code::FeatureHover;
    never->triggers = ".";
    silent.ed->addService(never, 10);
    const std::size_t line = 5000;
    quiet.typeAtEndOf(line, "    int value = ");
    silent.typeAtEndOf(line, "    int value = ");
    // Words, calls (signature triggers), a completion trigger and spaces: new requests all along.
    const std::string keys = "alpha(beta, gamma.delta) + epsilon(zeta, eta.theta) - iota";
    std::uint64_t requests[2] = {0, 0}, stale = 0;
    for (std::size_t k = 0; k < keys.size(); ++k) {
        CAPTURE(k);
        const std::string ch(1, keys[k]);
        KeyCost cost[2];
        Loaded* runs[2] = {&quiet, &silent};
        const std::size_t hoversBefore = never->hovers.size();
        if (k % 12 == 5)
            for (Loaded* f : runs) {
                f->ctx.update(CodeEditor::kFoldRefreshSeconds + 0.1);  // the fold refresh would end a rest
                f->frame();
                const auto at = f->te.rectAt({line, f->te.caret().column - 2});  // in view
                REQUIRE(at);
                f->ctx.queueEvent(f->win.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse,
                                                                at->center(), 0, 0, 0, {}});
                f->frame();
                f->ctx.update(TextEdit::kHoverSeconds + 0.1);
                f->frame();
            }
        if (k % 12 == 5) REQUIRE(never->hovers.size() == hoversBefore + 1);
        for (int r = 0; r < 2; ++r) {
            Loaded& f = *runs[r];
            f.reset();
            f.type(ch);
            cost[r] = {f.te.stats(), f.font->calls(), f.ed->highlighter()->stats().linesLexed,
                       f.ed->highlighter()->stats().bytesLexed};
            requests[r] += f.ed->stats().requests;
        }
        stale += silent.ed->stats().staleReplies;
        CHECK(sameCost(cost[0], cost[1]));
        CHECK(cost[1].te.linesLaidOut <= 1);
        CHECK(cost[1].linesLexed <= 1);
        CHECK_FALSE(silent.ed->completionOpen());
        CHECK_FALSE(silent.ed->signatureOpen());
        CHECK_FALSE(silent.ed->hoverOpen());
        CHECK_FALSE(quiet.ed->hoverOpen());
    }
    CHECK(quiet.te.text() == silent.te.text());
    // Requests were made (completion for each word and after '.', signature help at '(' and ','),
    // none was answered, and the superseded ones went stale without blocking anything.
    CHECK(never->completions.size() >= 6);
    CHECK(never->signatures.size() >= 4);
    CHECK(never->hovers.size() >= 4);
    for (const auto& reply : never->hoverReplies) CHECK(reply.stale());  // every hover ended
    // (the hover requests were made between the measured keys)
    CHECK(requests[1] == never->completions.size() + never->signatures.size());
    CHECK(stale > 0);
    CHECK(requests[0] == 0);
}

TEST_CASE("publishing 2 000 diagnostics touches each once") {
    Loaded f;
    const std::vector<Diagnostic> load = diagnosticsLoad();
    // A changed list (every message): each diagnostic pushed once, each marked line set once.
    std::vector<Diagnostic> changed = load;
    for (Diagnostic& d : changed) d.message += "!";
    f.reset();
    f.service->publish(changed);
    CHECK(f.ed->stats().diagnosticsPushed == kDiagnostics);
    CHECK(f.ed->stats().markersSet <= markedLines(changed));
    CHECK(f.ed->stats().markersSet > 0);
    // setDecorations replaces the layer: nothing is mapped through a change.
    CHECK(f.te.stats().decorationsMapped == 0);
    CHECK(f.te.stats().markersMapped == 0);
    CHECK(f.te.decorations(f.te.decorationLayer("diagnostics")).size() == kDiagnostics);
    // The same list again changes nothing and pushes nothing.
    f.reset();
    f.service->publish(changed);
    CHECK(f.ed->stats().diagnosticsPushed == 0);
    CHECK(f.ed->stats().markersSet == 0);
    // A keystroke after the publish maps only the decorations that may meet its line (the
    // edited line's and the multi-line ones: the 2e-2 rule), and sets only its line's marker.
    const std::size_t line = 6000;
    f.typeAtEndOf(line, "    int value = 1; // edited");
    const std::size_t decorations = f.decorationsNear(line);
    REQUIRE(decorations < 20);
    f.reset();
    f.type("x");
    CHECK(f.te.stats().decorationsMapped <= decorations);
    CHECK(f.ed->stats().diagnosticsPushed == 0);
    CHECK(f.ed->stats().markersSet <= 1);
    // The markers still agree with the diagnostics on every line.
    std::set<std::size_t> marked;
    for (const Diagnostic& d : f.ed->diagnostics())
        if (d.severity != Severity::Hint) marked.insert(d.range.start.line);
    for (std::size_t l = 0; l < kLines; ++l) {
        CAPTURE(l);
        CHECK((f.te.gutterMarker("diagnostics", l) != nullptr) == (marked.count(l) == 1));
    }
}

// ---- the final review: folding refreshes only the block an edit touched ------------------------

namespace {

// `blocks` top-level C++ functions of six lines each (three fold regions apiece).
std::string foldBlocks(std::size_t blocks) {
    std::string s;
    for (std::size_t i = 0; i < blocks; ++i)
        s += "void f" + std::to_string(i) + "() {\n    int a = 1;\n    if (a) {\n        a = 2;\n    }\n}\n";
    return s;
}

}  // namespace

TEST_CASE("a fold refresh after a small edit scans the enclosing block, not the document") {
    wb::code::test::CodeFixture f(foldBlocks(17000));  // 102 000 lines
    CodeEditor ed(f.te, wb::code::CodeOptions{.lexer = wb::code::cppLexer()});
    REQUIRE(f.te.document().lineCount() > 100000);
    CHECK(std::vector<wb::FoldRegion>(f.te.foldRegions().begin(), f.te.foldRegions().end()) ==
          wb::indentFoldRegions(f.te.document(), f.te.tabWidth()));
    auto settle = [&f] { f.ctx.update(CodeEditor::kFoldRefreshSeconds + 0.1); };
    auto right = [&f] {
        return std::vector<wb::FoldRegion>(f.te.foldRegions().begin(), f.te.foldRegions().end()) ==
               wb::indentFoldRegions(f.te.document(), f.te.tabWidth());
    };
    settle();
    const std::size_t block = 6000 * 6;  // a block in the middle
    SUBCASE("a character typed") {
        ed.resetStats();
        f.te.document().replace({{block + 1, 8}, {block + 1, 8}}, "x");
        settle();
        CHECK(ed.stats().foldLinesScanned > 0);
        CHECK(ed.stats().foldLinesScanned <= 3 * 6 + 2);
        CHECK(right());
    }
    SUBCASE("a line dedented to the top level splits the block") {
        ed.resetStats();
        f.te.document().replace({{block + 3, 0}, {block + 3, 8}}, "");
        settle();
        CHECK(ed.stats().foldLinesScanned <= 3 * 6 + 2);
        CHECK(right());
    }
    SUBCASE("edits in two blocks between refreshes") {
        ed.resetStats();
        f.te.document().replace({{block + 1, 0}, {block + 1, 0}}, "    {\n");
        f.te.document().replace({{block + 61, 0}, {block + 61, 0}}, "\n\n");
        settle();
        CHECK(ed.stats().foldLinesScanned <= 13 * 6);
        CHECK(right());
    }
    SUBCASE("a reset scans everything once") {
        f.te.setText(foldBlocks(10));
        ed.resetStats();
        f.ctx.update(0);
        CHECK(ed.stats().foldLinesScanned >= 60);
        CHECK(right());
    }
}

TEST_CASE("incremental fold refreshes agree with a full scan through random edits") {
    std::uint64_t seed = 12345;
    auto next = [&seed](std::size_t n) {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<std::size_t>((seed >> 33) % n);
    };
    std::string text;
    for (int i = 0; i < 200; ++i) text += std::string(next(4) * 2, ' ') + (next(6) ? "x" : "") + "\n";
    wb::code::test::CodeFixture f(text);
    CodeEditor ed(f.te, wb::code::CodeOptions{.lexer = wb::code::cppLexer()});
    for (int step = 0; step < 300; ++step) {
        wb::TextDocument& d = f.te.document();
        const int edits = 1 + static_cast<int>(next(3));
        for (int e = 0; e < edits; ++e) {
            const std::size_t line = next(d.lineCount());
            const std::size_t len = d.lineLength(line);
            switch (next(4)) {
            case 0: d.replace({{line, 0}, {line, 0}}, std::string(next(3) * 2, ' ') + "y\n"); break;
            case 1:
                if (line + 1 < d.lineCount()) d.replace({{line, 0}, {line + 1, 0}}, "");
                break;
            case 2: d.replace({{line, 0}, {line, std::min<std::size_t>(len, 2)}}, ""); break;
            default: d.replace({{line, len}, {line, len}}, next(2) ? "\n  z" : "\n"); break;
            }
        }
        f.ctx.update(CodeEditor::kFoldRefreshSeconds + 0.1);
        INFO("step " << step);
        REQUIRE(std::vector<wb::FoldRegion>(f.te.foldRegions().begin(), f.te.foldRegions().end()) ==
                wb::indentFoldRegions(d, f.te.tabWidth()));
    }
}
