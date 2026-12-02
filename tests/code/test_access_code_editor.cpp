#include <doctest/doctest.h>

#include <cstddef>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "code_fixture.hpp"
#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/popup.hpp"

// Task 5 of Layer 4e: the code editor's accessibility. The completion list is a List whose rows
// are parts, the hover card and the signature hint are Tooltips, and the gutter is no node.

namespace {

using wb::AccessRole;
using wb::Key;
using wb::TextPosition;
using wb::code::CodeEditor;
using wb::code::CodeOptions;
using wb::code::CompletionItem;
using wb::code::CompletionResult;
using wb::code::Diagnostic;
using wb::code::ParameterInfo;
using wb::code::Severity;
using wb::code::SignatureHelpInfo;
using wb::code::SignatureInfo;
using wb::code::test::CodeFixture;
using wb::code::test::HostService;

CodeOptions cpp() {
    CodeOptions o;
    o.uri = "file:///a.cpp";
    o.lexer = wb::code::cppLexer();
    return o;
}

CompletionResult result(std::initializer_list<const char*> labels) {
    CompletionResult r;
    for (const char* l : labels) r.items.push_back(CompletionItem{.label = l});
    return r;
}

wb::Popup* popupTagged(wb::Window& w, std::string_view tag) {
    for (const auto& c : w.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->tag() == tag) return p;
    return nullptr;
}

wb::ListView* completionList(wb::Window& w) {
    wb::Popup* p = popupTagged(w, "code-completion");
    REQUIRE(p);
    for (const auto& c : p->children())
        if (auto* l = dynamic_cast<wb::ListView*>(c.get())) return l;
    return nullptr;
}

wb::AccessNodeId idOf(const wb::Widget& w, std::uint32_t part = 0) { return {w.serial(), part}; }

// Installs a recording bridge with an active reader and settles.
struct Reader {
    CodeFixture& f;
    wb::test::RecordingAccessBridge bridge;
    explicit Reader(CodeFixture& fx) : f(fx) {
        f.ctx.setAccessibilityBridge(&bridge);
        f.ctx.setScreenReaderActive(true);
        frame();
    }
    ~Reader() { f.ctx.setAccessibilityBridge(nullptr); }
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    void frame() {
        f.ctx.update(0);
        f.ctx.render();
        f.ctx.update(0);
    }
    wb::AccessTree& tree() {
        REQUIRE(f.ctx.accessibilityTree() != nullptr);
        return *f.ctx.accessibilityTree();
    }
};

constexpr const char* kBody = "int f() {\n    \n}\n";

}  // namespace

TEST_CASE("an open completion list exposes its rows") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    Reader r(f);
    f.type("r");
    REQUIRE(svc->completions.size() == 1);
    svc->completionReplies[0](result({"return", "result", "repeat"}));
    REQUIRE(ed.completionOpen());
    r.frame();
    wb::ListView* list = completionList(f.win);
    REQUIRE(list);

    const wb::AccessNode* node = r.tree().node(idOf(*list));
    REQUIRE(node != nullptr);
    CHECK(node->info.role == AccessRole::List);
    CHECK(node->info.rowCount == 3);
    // The rows are parts; the bound row widgets are not nodes as well.
    REQUIRE(node->children.size() == 3);
    const std::vector<std::string> labels = ed.completionLabels();
    REQUIRE(labels.size() == 3);
    const std::size_t current = list->currentIndex().value_or(99);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(node->children[i] == idOf(*list, static_cast<std::uint32_t>(i + 1)));
        const wb::AccessNode* row = r.tree().node(node->children[i]);
        REQUIRE(row != nullptr);
        CHECK(row->info.role == AccessRole::ListItem);
        CHECK(row->info.name == labels[i]);
        CHECK(row->info.rowIndex == static_cast<int>(i));
        CHECK(row->info.states.selectable);
        CHECK(row->info.states.selected == (i == current));
        CHECK(row->rect.h > 0);
    }

    // Down moves the highlight: the selected row follows the current one.
    f.key(Key::Down);
    r.frame();
    const std::size_t moved = list->currentIndex().value_or(99);
    REQUIRE(moved < 3);
    REQUIRE(moved != current);
    for (std::size_t i = 0; i < 3; ++i) {
        const wb::AccessNode* row = r.tree().node(idOf(*list, static_cast<std::uint32_t>(i + 1)));
        REQUIRE(row != nullptr);
        CHECK(row->info.states.selected == (i == moved));
    }

    // Closed, the list leaves the tree.
    f.key(Key::Escape);
    r.frame();
    CHECK_FALSE(ed.completionOpen());
    CHECK(r.tree().node(idOf(*list)) == nullptr);
}

TEST_CASE("the hover card and the signature hint are Tooltip nodes") {
    CodeFixture f("int f(int a, int b);\nint main() {\n    x;\n}\n");
    auto svc = std::make_shared<HostService>();
    svc->synchronous = true;
    SignatureInfo sig;
    sig.label = "f(int a, int b)";
    sig.parameters = {ParameterInfo{2, 7, {}}, ParameterInfo{9, 14, {}}};
    svc->syncSignature = SignatureHelpInfo{};
    svc->syncSignature->signatures.push_back(std::move(sig));
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    Reader r(f);

    svc->publish({Diagnostic{{{2, 4}, {2, 5}}, Severity::Error, "x is undeclared", {}, {}}});
    f.caret({0, 0});
    REQUIRE(ed.nextDiagnostic());
    REQUIRE(ed.hoverOpen());
    r.frame();
    wb::Popup* card = popupTagged(f.win, "code-hover");
    REQUIRE(card);
    const wb::AccessNode* cardNode = r.tree().node(idOf(*card));
    REQUIRE(cardNode != nullptr);
    CHECK(cardNode->info.role == AccessRole::Tooltip);
    CHECK(r.tree().dump(f.win.id()).find("x is undeclared") != std::string::npos);

    f.caret({2, 5});
    REQUIRE(ed.triggerSignatureHelp());
    REQUIRE(ed.signatureOpen());
    r.frame();
    wb::Popup* hint = popupTagged(f.win, "code-signature");
    REQUIRE(hint);
    const wb::AccessNode* hintNode = r.tree().node(idOf(*hint));
    REQUIRE(hintNode != nullptr);
    CHECK(hintNode->info.role == AccessRole::Tooltip);
}

TEST_CASE("the code editor's gutter is no node") {
    CodeFixture f(kBody);
    CodeEditor ed(f.te, cpp());
    REQUIRE(f.te.lineNumbers());
    REQUIRE(f.te.gutterWidth() > 0);
    Reader r(f);
    const wb::AccessNode* node = r.tree().node(idOf(f.te));
    REQUIRE(node != nullptr);
    CHECK(node->info.role == AccessRole::TextArea);
    CHECK(node->info.value == kBody);
    CHECK(node->children.empty());  // the line numbers, folding and diagnostics columns are drawn
}
