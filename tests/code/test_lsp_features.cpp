// LspClient's features through a real CodeEditor over a FakeTransport: completion (text edits,
// trigger characters, snippets, incomplete answers, size bounds), hover, signature help,
// go-to-definition and formatting, and the cancellation of every request 2f-1 makes stale. A
// delay in a test is a hold (P6): the fake answers a held request only through its
// $/cancelRequest, and tests that need an answer to a held request script it with
// sendFromServer. Every wait is a counted condition or a hang guard (pumpUntil / waitUntil).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "fake_lsp_server.hpp"
#include "fake_transport.hpp"
#include "lsp_convert.hpp"
#include "lsp_fixture.hpp"
#include "lsp_rpc.hpp"
#include "test_support.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

using wb::Key;
using wb::TextPosition;
using wb::TextRange;
using wb::TextSelection;
using wb::code::CodeEditor;
using wb::code::CodeOptions;
using wb::code::CompletionKind;
using wb::code::Json;
using wb::code::Location;
using wb::code::LspClient;
using wb::code::LspServerConfig;
using wb::code::LspState;
using wb::code::test::FakeLspServer;
using wb::code::test::FakeServerLink;
using wb::code::test::FakeTransport;
using wb::code::test::pumpUntil;
using wb::code::test::waitUntil;

namespace {

constexpr const char* kUri = "file:///a.lua";
constexpr int kHold = 60000;

using Labels = std::vector<std::string>;

Json obj(std::initializer_list<std::pair<std::string, Json>> members) {
    Json j = Json::object();
    for (const auto& [k, v] : members) j.set(k, v);
    return j;
}

Json pos(std::int64_t line, std::int64_t character) { return obj({{"line", line}, {"character", character}}); }

Json lspRange(std::int64_t l0, std::int64_t c0, std::int64_t l1, std::int64_t c1) {
    return obj({{"start", pos(l0, c0)}, {"end", pos(l1, c1)}});
}

Json labelsList(std::initializer_list<const char*> labels, bool incomplete = false) {
    Json items = Json::array();
    for (const char* l : labels) items.push(obj({{"label", l}}));
    return obj({{"isIncomplete", incomplete}, {"items", std::move(items)}});
}

FakeLspServer::Options options(int replyDelayMs = 0) {
    FakeLspServer::Options o;
    o.replyDelayMs = replyDelayMs;
    return o;
}

LspServerConfig fakeConfig() {
    LspServerConfig c;
    c.name = "fake";
    c.languageIds = {"lua"};
    return c;
}

void collectLabels(const wb::Widget& w, std::vector<wb::Label*>& out) {
    for (const auto& c : w.children()) {
        if (auto* l = dynamic_cast<wb::Label*>(c.get())) out.push_back(l);
        collectLabels(*c, out);
    }
}

wb::Popup* popupTagged(wb::Window& w, std::string_view tag) {
    for (const auto& c : w.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->tag() == tag) return p;
    return nullptr;
}

// The visible Labels' texts of a popup, in order.
std::vector<std::string> shownTexts(const wb::Widget& w) {
    std::vector<wb::Label*> all;
    collectLabels(w, all);
    std::vector<std::string> out;
    for (wb::Label* l : all)
        if (l->visible()) out.push_back(l->text());
    return out;
}

// The text of the signature hint's active parameter (empty when there is none).
std::string activeParameter(wb::Window& w) {
    wb::Popup* p = popupTagged(w, "code-signature");
    if (!p) return {};
    std::vector<wb::Label*> all;
    collectLabels(*p, all);
    for (wb::Label* l : all)
        if (l->tag() == "active-parameter") return l->text();
    return {};
}

// A window with a TextEdit, a CodeEditor on kUri (language "lua", no lexer) and an LspClient
// over a FakeTransport added to it as a service, Running.
struct Features {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::TextEdit& te;
    std::unique_ptr<CodeEditor> editor;
    FakeServerLink server;
    std::shared_ptr<LspClient> client;

    explicit Features(std::string_view text, FakeLspServer::Options o = options())
        : Features(text, std::make_unique<FakeTransport>(std::move(o))) {}
    Features(std::string_view text, std::unique_ptr<FakeTransport> t)
        : win(ctx.createWindow({.size = {600, 400}})),
          te(win.root().add<wb::Column>().add<wb::TextEdit>()),
          server(t->link()) {
        ctx.setPlatform(&platform);
        te.setText(text);
        te.layout().stretch = 1;
        ctx.update(0);
        editor = std::make_unique<CodeEditor>(te, CodeOptions{.uri = kUri, .languageId = "lua"});
        client = LspClient::start(ctx, std::move(t), fakeConfig());
        editor->addService(client);
        REQUIRE(pumpUntil(ctx, [&] { return client->state() == LspState::Running; }));
    }
    ~Features() {
        editor.reset();
        client.reset();
    }
    Features(const Features&) = delete;
    Features& operator=(const Features&) = delete;

    CodeEditor& ed() { return *editor; }
    wb::TextDocument& doc() { return te.document(); }

    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void caret(TextPosition p) {
        te.focus();
        te.setSelection({p, p});
        te.revealPosition(p);
        ctx.update(0);
    }
    wb::Vec2 at(TextPosition p) const {
        const auto r = te.rectAt(p);
        REQUIRE(r);
        return r->center();
    }
    void movePointer(wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, p, 0, 0, 0, {}});
        ctx.update(0);
    }

    std::vector<Json> messages() const {
        return server.withServer([](const FakeLspServer& s) { return s.messages(); });
    }
    // The ids of the requests with `method`, in order.
    std::vector<std::int64_t> ids(std::string_view method) const {
        std::vector<std::int64_t> out;
        for (const Json& m : messages())
            if (m["method"].asString() == method && m.find("id")) out.push_back(m["id"].asInt());
        return out;
    }
    // The params of every message with `method`, in order.
    std::vector<Json> sent(std::string_view method) const {
        std::vector<Json> out;
        for (const Json& m : messages())
            if (m["method"].asString() == method) out.push_back(m["params"]);
        return out;
    }
    bool cancelled(std::int64_t id) const {
        for (const Json& p : sent("$/cancelRequest"))
            if (p["id"].asInt(-1) == id) return true;
        return false;
    }
    // Pumps until the fake saw `n` requests with `method`.
    bool requested(std::string_view method, std::size_t n, double dt = 0) {
        return pumpUntil(ctx, [&] { return ids(method).size() >= n; }, 10, dt);
    }
    bool cancelSeen(std::int64_t id) {
        return pumpUntil(ctx, [&] { return cancelled(id); });
    }
    // A scripted response to request `id` (a held one, or one answered or cancelled already).
    void respond(std::int64_t id, Json result) {
        server.sendFromServer(obj({{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}}));
    }
    // Pumps until the client counted `n` answers to cancelled ids in all.
    bool lateAnswers(std::uint64_t n) {
        return pumpUntil(ctx, [&] { return client->stats().lateAnswers >= n; });
    }
};

}  // namespace

// ---- completion -----------------------------------------------------------------------------------

TEST_CASE("server completion opens the list and accepts its text edit") {
    Features f("x = 1\n()\n");
    f.caret({1, 0});
    f.type("a");
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionOpen(); }));
    CHECK(f.ed().completionLabels() == Labels{"alpha", "alphabet"});
    f.type("l");
    CHECK(f.ed().completionLabels() == Labels{"alpha", "alphabet"});
    // Asked again at the current revision, so the answer keeps the items' text edits. The fake's
    // edits cover the word ("al"), so "()" stays; the next case uses edits wider than the word,
    // which tell whether the range was used.
    REQUIRE(f.ed().triggerCompletion());
    REQUIRE(f.requested("textDocument/completion", 2));
    CHECK(f.sent("textDocument/completion").back()["position"] == pos(1, 2));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.client->stats().itemsConverted >= 4; }));
    REQUIRE(f.ed().completionLabels() == Labels{"alpha", "alphabet"});
    f.key(Key::Enter);
    CHECK(f.doc().lineText(1) == "alpha()");
    CHECK(f.te.caret() == TextPosition{1, 5});
}

TEST_CASE("a completion text edit wider than the word replaces its whole range") {
    Features f("x = 1\n()\n", options(kHold));
    f.caret({1, 0});
    f.type("a");
    f.type("l");
    REQUIRE(f.requested("textDocument/completion", 1));
    // Asked again at the current revision (the first request's answer would be older).
    REQUIRE(f.ed().triggerCompletion());
    REQUIRE(f.requested("textDocument/completion", 2));
    Json items = Json::array();
    for (const char* w : {"alpha", "alphabet"})
        items.push(obj({{"label", w}, {"textEdit", obj({{"range", lspRange(1, 0, 1, 4)}, {"newText", w}})}}));
    f.respond(f.ids("textDocument/completion")[1], obj({{"isIncomplete", false}, {"items", std::move(items)}}));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionOpen(); }));
    CHECK(f.ed().completionLabels() == Labels{"alpha", "alphabet"});
    f.key(Key::Enter);
    CHECK(f.doc().lineText(1) == "alpha");  // "al()" replaced: the range was used
    CHECK(f.te.caret() == TextPosition{1, 5});
}

TEST_CASE("a trigger character from the server asks with its character") {
    Features f("\n");
    f.caret({0, 0});
    f.type("x");
    REQUIRE(f.requested("textDocument/completion", 1));
    f.type(".");
    REQUIRE(f.requested("textDocument/completion", 2));
    const std::vector<Json> asks = f.sent("textDocument/completion");
    CHECK(asks[0]["context"] == obj({{"triggerKind", 1}}));
    CHECK(asks[1]["context"] == obj({{"triggerKind", 2}, {"triggerCharacter", "."}}));
    CHECK(asks[1]["position"] == pos(0, 2));
    CHECK(asks[1]["textDocument"]["uri"].asString() == kUri);
}

TEST_CASE("a snippet item from the server expands") {
    FakeLspServer::Options o = options();
    o.snippetItem = true;
    Features f("\n", o);
    f.caret({0, 0});
    f.type("s");
    f.type("n");
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionLabels() == Labels{"snip"}; }));
    f.key(Key::Enter);
    CHECK(f.doc().lineText(0) == "snip(x)");
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 5}, {0, 6}}});
}

TEST_CASE("a superseded completion is cancelled and its answer dropped") {
    Features f("x\n\n\n", options(kHold));
    f.caret({1, 0});
    f.type("a");
    REQUIRE(f.requested("textDocument/completion", 1));
    const std::int64_t first = f.ids("textDocument/completion")[0];
    const std::uint64_t staleBefore = f.ed().stats().staleReplies;
    // Another word before the answer: the session ends, its reply goes stale and its on-stale
    // callback cancels the request.
    f.key(Key::Down);
    f.type("b");
    REQUIRE(f.requested("textDocument/completion", 2));
    const std::int64_t second = f.ids("textDocument/completion")[1];
    REQUIRE(f.cancelSeen(first));
    CHECK_FALSE(f.cancelled(second));
    CHECK(f.ed().stats().staleReplies == staleBefore + 1);
    CHECK(f.client->stats().cancelled == 1);
    // The first one's answer (the fake's -32800, then a scripted one) is dropped.
    f.respond(first, labelsList({"apple", "banana"}));
    REQUIRE(f.lateAnswers(2));
    CHECK_FALSE(f.ed().completionOpen());
    f.respond(second, labelsList({"apple", "banana", "berry"}));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionOpen(); }));
    CHECK(f.ed().completionLabels() == Labels{"banana", "berry"});
}

TEST_CASE("removing the client's service cancels its in-flight requests") {
    Features f("x \n\n", options(kHold));
    f.caret({1, 0});
    f.type("a");
    REQUIRE(f.ed().formatDocument());
    REQUIRE(f.requested("textDocument/completion", 1));
    REQUIRE(f.requested("textDocument/formatting", 1));
    const std::int64_t completion = f.ids("textDocument/completion")[0];
    const std::int64_t format = f.ids("textDocument/formatting")[0];
    REQUIRE(f.ed().removeService(*f.client));
    REQUIRE(f.cancelSeen(completion));
    REQUIRE(f.cancelSeen(format));
    CHECK(f.client->stats().cancelled == 2);
    REQUIRE(f.lateAnswers(2));  // the fake's -32800 answers
    CHECK(f.doc().text() == "x \na\n");
}

TEST_CASE("a late completion in the same word is filtered and its ranges dropped") {
    {
        // toCompletion keeps a text edit's range only at the request's revision.
        wb::TextDocument d("al()\n");
        Json items = Json(Json::Array{obj({{"label", "alpha"},
                                           {"textEdit", obj({{"range", lspRange(0, 0, 0, 4)}, {"newText", "alpha"}})},
                                           {"additionalTextEdits", Json(Json::Array{obj(
                                                {{"range", lspRange(1, 0, 1, 0)}, {"newText", "x"}})})}})});
        const auto same = wb::code::detail::toCompletion(d, items, false, true, 10);
        REQUIRE(same.items.size() == 1);
        CHECK(same.items[0].range == TextRange{{0, 0}, {0, 4}});
        CHECK(same.items[0].additionalEdits.size() == 1);
        const auto older = wb::code::detail::toCompletion(d, items, false, false, 10);
        REQUIRE(older.items.size() == 1);
        CHECK_FALSE(older.items[0].range);
        CHECK(older.items[0].additionalEdits.empty());
        CHECK(older.items[0].insertText == "alpha");
    }
    Features f("()\n", options(kHold));
    f.caret({0, 0});
    // Both characters before any answer (answers are delivered only by updates).
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"a"});
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"l"});
    f.ctx.update(0);
    REQUIRE(f.requested("textDocument/completion", 1));
    CHECK(f.sent("textDocument/completion")[0]["position"] == pos(0, 1));
    // The answer to the "a" request: its edits would replace "al()" (a range 2f-1 accepts at
    // the request's revision); asked at an older revision, they are dropped.
    Json items = Json::array();
    for (const char* w : {"alpha", "alphabet"})
        items.push(obj({{"label", w}, {"textEdit", obj({{"range", lspRange(0, 0, 0, 4)}, {"newText", w}})}}));
    f.respond(f.ids("textDocument/completion")[0], obj({{"isIncomplete", false}, {"items", std::move(items)}}));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionOpen(); }));
    CHECK(f.ids("textDocument/completion").size() == 1);
    CHECK(f.ed().completionLabels() == Labels{"alpha", "alphabet"});
    f.key(Key::Enter);
    CHECK(f.doc().lineText(0) == "alpha()");  // only the word before the caret was replaced
    CHECK(f.te.caret() == TextPosition{0, 5});
}

TEST_CASE("a fifty-thousand-item answer converts at most kMaxCompletionItems") {
    FakeLspServer::Options o = options();
    o.completionCount = 50000;
    Features f("\n", o);
    f.caret({0, 0});
    f.type("w");
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionOpen(); }));
    const wb::code::LspStats s = f.client->stats();
    CHECK(s.itemsConverted == CodeEditor::kMaxCompletionItems);
    // The I/O thread kept kMaxCompletionItems + 1 (2 001) of the 50 000 (no word starts with "w").
    CHECK(s.truncated == 50000 - (CodeEditor::kMaxCompletionItems + 1));
    CHECK(f.ed().stats().completionItemsDropped == 0);  // the editor got no more than its bound
    // The answer is incomplete: the next character asks again.
    f.type("0");
    REQUIRE(f.requested("textDocument/completion", 2));
    CHECK(f.sent("textDocument/completion")[1]["context"] == obj({{"triggerKind", 3}}));
}

TEST_CASE("a server completion kind out of range is Text") {
    SUBCASE("toCompletion") {
        wb::TextDocument d("abc\n");
        Json items = Json::array();
        items.push(obj({{"label", "zero"}, {"kind", 0}}));
        items.push(obj({{"label", "big"}, {"kind", 99}}));
        items.push(obj({{"label", "fn"}, {"kind", 3}}));
        items.push(obj({{"label", "none"}}));
        const auto r = wb::code::detail::toCompletion(d, items, false, true, 10);
        REQUIRE(r.items.size() == 4);
        CHECK(r.items[0].kind == CompletionKind::Text);
        CHECK(r.items[1].kind == CompletionKind::Text);
        CHECK(r.items[2].kind == CompletionKind::Function);
        CHECK(r.items[3].kind == CompletionKind::Text);
        CHECK_FALSE(r.incomplete);
    }
    SUBCASE("through the editor") {
        Features f("\n", options(kHold));
        f.caret({0, 0});
        f.type("a");
        REQUIRE(f.requested("textDocument/completion", 1));
        Json items = Json::array();
        items.push(obj({{"label", "ax"}, {"kind", 0}}));
        items.push(obj({{"label", "ay"}, {"kind", 99}}));
        f.respond(f.ids("textDocument/completion")[0], std::move(items));
        REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionOpen(); }));
        CHECK(f.ed().completionLabels() == Labels{"ax", "ay"});
    }
}

TEST_CASE("an incomplete answer asks again and drops the older answer") {
    Features f("\n", options(kHold));
    f.caret({0, 0});
    f.type("a");
    REQUIRE(f.requested("textDocument/completion", 1));
    f.respond(f.ids("textDocument/completion")[0], labelsList({"alpha", "alphabet"}, true));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionOpen(); }));
    f.type("l");  // incomplete: asked again
    REQUIRE(f.requested("textDocument/completion", 2));
    const std::int64_t older = f.ids("textDocument/completion")[1];
    CHECK(f.sent("textDocument/completion")[1]["context"] == obj({{"triggerKind", 3}}));
    f.type("p");  // asked again; the older request is superseded and cancelled
    REQUIRE(f.requested("textDocument/completion", 3));
    const std::int64_t newer = f.ids("textDocument/completion")[2];
    REQUIRE(f.cancelSeen(older));
    // The older one's answer (the fake's -32800, then a scripted one) never shows.
    f.respond(older, labelsList({"alpOLD"}));
    REQUIRE(f.lateAnswers(2));
    CHECK(f.ed().completionLabels() == Labels{"alpha", "alphabet"});
    f.respond(newer, labelsList({"alpaca"}));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionLabels() == Labels{"alpaca"}; }));
}

TEST_CASE("a crash mid-completion fails the client and clears its diagnostics") {
    FakeLspServer::Options o = options();
    o.mode = "crash-on-completion";
    Features f("bad\n", o);
    Json d = obj({{"range", lspRange(0, 0, 0, 3)}, {"severity", 2}, {"message", "bad word"}});
    f.server.sendFromServer(obj({{"jsonrpc", "2.0"},
                                 {"method", "textDocument/publishDiagnostics"},
                                 {"params", obj({{"uri", kUri}, {"diagnostics", Json(Json::Array{d})}})}}));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().diagnostics().size() == 1; }));
    f.caret({1, 0});
    f.type("a");
    REQUIRE(pumpUntil(f.ctx, [&] { return f.client->state() == LspState::Failed; }));
    CHECK(f.ed().diagnostics().empty());
    const auto layer = f.te.decorations(f.te.decorationLayer("diagnostics", 10));
    CHECK(layer.empty());
    CHECK(f.client->features() == 0);
    // Typing goes on and asks nothing.
    const std::uint64_t requests = f.ed().stats().requests;
    f.type("b");
    f.type("c");
    f.ctx.update(0);
    CHECK(f.doc().lineText(1) == "abc");
    CHECK(f.ed().stats().requests == requests);
}

// ---- hover ----------------------------------------------------------------------------------------

TEST_CASE("a hover that ended sends $/cancelRequest") {
    Features f("alpha beta\n", options(kHold));
    f.caret({1, 0});
    f.movePointer(f.at({0, 7}));
    REQUIRE(f.requested("textDocument/hover", 1, 0.02));
    const std::int64_t id = f.ids("textDocument/hover")[0];
    CHECK(f.sent("textDocument/hover")[0]["position"] == pos(0, 7));
    f.type("x");  // typing ends the hover: its reply goes stale
    REQUIRE(f.cancelSeen(id));
    CHECK(f.client->stats().cancelled == 1);
}

TEST_CASE("hover markdown becomes plain text and a code fence sets the language") {
    using wb::code::detail::markdownToPlain;
    std::string lang = "x";
    CHECK(markdownToPlain("**bold** and __strong__", &lang) == "bold and strong");
    CHECK(lang.empty());
    CHECK(markdownToPlain("use `a__b` here", nullptr) == "use a__b here");
    CHECK(markdownToPlain("# Title\n## Sub", nullptr) == "Title\nSub");
    CHECK(markdownToPlain("see [the docs](https://x.y/z) now", nullptr) == "see the docs now");
    CHECK(markdownToPlain("a\n```lua\nlocal **x**\n```\nb", &lang) == "a\nlocal **x**\nb");
    CHECK(lang == "lua");
    CHECK(markdownToPlain("```\nx\n```\n```cpp\ny\n```", &lang) == "x\ny");
    CHECK(lang.empty());  // the first fence names none
    CHECK(markdownToPlain("escaped \\*star\\*\n\n\n", nullptr) == "escaped *star*");
    {
        // toHover: one fence only keeps its language; MarkedString forms; plaintext as it is.
        wb::TextDocument d("abc\n");
        const auto only = wb::code::detail::toHover(
            d, obj({{"contents", obj({{"kind", "markdown"}, {"value", "```lua\nlocal x\n```"}})}}), false, true);
        REQUIRE(only);
        CHECK(only->text == "local x");
        CHECK(only->language == "lua");
        const auto marked = wb::code::detail::toHover(
            d, obj({{"contents", obj({{"language", "cpp"}, {"value", "int x"}})}, {"range", lspRange(0, 1, 0, 2)}}),
            false, true);
        REQUIRE(marked);
        CHECK(marked->text == "int x");
        CHECK(marked->language == "cpp");
        CHECK(marked->range == TextRange{{0, 1}, {0, 2}});
        const auto list = wb::code::detail::toHover(
            d, obj({{"contents", Json(Json::Array{Json("**x**"), obj({{"language", "cpp"}, {"value", "int x"}})})}}),
            false, false);
        REQUIRE(list);
        CHECK(list->text == "x\nint x");
        CHECK(list->language.empty());
        CHECK_FALSE(list->range);
        const auto plain = wb::code::detail::toHover(
            d, obj({{"contents", obj({{"kind", "plaintext"}, {"value", "**as is**"}})}}), false, true);
        REQUIRE(plain);
        CHECK(plain->text == "**as is**");
        CHECK_FALSE(wb::code::detail::toHover(d, Json(), false, true));
        CHECK_FALSE(wb::code::detail::toHover(d, obj({{"contents", ""}}), false, true));
    }
    // Through the editor: the fake's "**alpha**\n```lua\nlocal alpha\n```".
    Features f("alpha beta\n");
    f.caret({1, 0});
    f.movePointer(f.at({0, 2}));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().hoverOpen(); }, 10, 0.02));
    wb::Popup* card = popupTagged(f.win, "code-hover");
    REQUIRE(card);
    CHECK(shownTexts(*card) == std::vector<std::string>{"alpha\nlocal alpha"});
}

TEST_CASE("the code from a hover's fences is told apart from its prose") {
    using wb::code::CodePart;
    // The text, and what of it is code between [ and ].
    const auto told = [](std::string_view markdown) {
        wb::TextDocument d("abc\n");
        const auto h = wb::code::detail::toHover(
            d, obj({{"contents", obj({{"kind", "markdown"}, {"value", std::string(markdown)}})}}), false, true);
        REQUIRE(h);
        std::string out;
        std::size_t at = 0;
        for (const CodePart& c : h->codeParts) {
            REQUIRE(c.begin >= at);
            REQUIRE(c.end > c.begin);
            REQUIRE(c.end <= h->text.size());
            out += h->text.substr(at, c.begin - at) + "[" + h->text.substr(c.begin, c.end - c.begin) + "]";
            at = c.end;
        }
        return out + h->text.substr(at);
    };
    CHECK(told("```cpp\n\xD7\x90 = b + 1;\n```\nThe docs.") == "[\xD7\x90 = b + 1;\n]The docs.");
    CHECK(told("Intro\n```lua\nx\n```\nmore\n~~~\ny\n\nz\n~~~\nend") == "Intro\n[x\n]more\n[y\n\nz\n]end");
    CHECK(told("Intro\n```lua\nx\ny") == "Intro\n[x\ny]");      // never closed
    CHECK(told("use `a = b` here") == "use a = b here");              // prose with a word of code
    CHECK(told("```lua\nx\n```") == "[x]");                         // nothing else
    CHECK(told("\n\n```\n\nx\n\n\n```\n\n") == "[x]");       // blank lines around it go
    CHECK(told("a\n```\n```\nb") == "a\nb");                      // an empty one
    // Values with a language, and documentation.
    wb::TextDocument d("abc\n");
    const auto list = wb::code::detail::toHover(
        d, obj({{"contents", Json(Json::Array{obj({{"language", "cpp"}, {"value", "int x"}}), Json("**x**")})}}), false,
        false);
    REQUIRE(list);
    CHECK(list->text == "int x\nx");
    CHECK(list->codeParts == std::vector<CodePart>{{0, 6}});
    const Json doc = obj({{"kind", "markdown"}, {"value", "a\n```\nb\n```"}});
    const auto sig = wb::code::detail::toSignatureHelp(obj({{"signatures", Json(Json::Array{obj(
        {{"label", "f(a)"}, {"documentation", doc}, {"parameters", Json(Json::Array{obj({{"label", "a"}, {"documentation", doc}})})}})})}}));
    REQUIRE(sig);
    CHECK(sig->signatures[0].documentationCode == std::vector<CodePart>{{2, 3}});
    REQUIRE(sig->signatures[0].parameters.size() == 1);
    CHECK(sig->signatures[0].parameters[0].documentationCode == std::vector<CodePart>{{2, 3}});
}

// ---- signature help -------------------------------------------------------------------------------

TEST_CASE("signature help maps label offsets and the active parameter") {
    {
        // UTF-16 offsets into a label with an astral character become byte offsets.
        Json sig = obj({{"label", "f(\xF0\x9F\x98\x80 a, b)"},
                        {"parameters", Json(Json::Array{obj({{"label", Json(Json::Array{Json(2), Json(6)})}}),
                                                        obj({{"label", "b"}})})},
                        {"activeParameter", 1}});
        const auto h = wb::code::detail::toSignatureHelp(
            obj({{"signatures", Json(Json::Array{sig})}, {"activeSignature", 5}, {"activeParameter", 0}}));
        REQUIRE(h);
        REQUIRE(h->signatures.size() == 1);
        CHECK(h->activeSignature == 0);
        CHECK(h->activeParameter == 1);  // the signature's own wins
        const auto& ps = h->signatures[0].parameters;
        REQUIRE(ps.size() == 2);
        CHECK(ps[0].begin == 2);
        CHECK(ps[0].end == 8);  // the emoji is 4 bytes, 2 units
        CHECK(ps[1].begin == 10);
        CHECK(ps[1].end == 11);
        CHECK_FALSE(wb::code::detail::toSignatureHelp(obj({{"signatures", Json::array()}})));
    }
    Features f("\n");
    f.caret({0, 0});
    f.type("f");
    f.type("n");
    f.type("(");
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().signatureOpen() && activeParameter(f.win) == "int a"; }));
    const Json first = f.sent("textDocument/signatureHelp")[0];
    CHECK(first["context"]["triggerKind"].asInt() == 2);
    CHECK(first["context"]["triggerCharacter"].asString() == "(");
    f.type("1");
    f.type(",");
    REQUIRE(pumpUntil(f.ctx, [&] { return activeParameter(f.win) == "int b"; }));
    const Json last = f.sent("textDocument/signatureHelp").back();
    CHECK(last["context"]["isRetrigger"].asBool());
}

TEST_CASE("toSignatureHelp converts a signature's parameters in one pass over its label") {
    using wb::code::detail::signatureUnitsScanned;
    SUBCASE("offset labels") {
        // 5 000 [start, end) pairs on a 30 000-byte label with astral characters, listed back to
        // front: the label is walked once (counted: a walk per offset would be about
        // 10 000 x 15 000 bytes).
        std::string label;
        for (int i = 0; i < 5000; ++i) label += "x\xF0\x9F\x98\x80,";  // 6 bytes, 4 units
        Json params = Json::array();
        for (int i = 4999; i >= 0; --i) params.push(obj({{"label", Json(Json::Array{Json(4 * i), Json(4 * i + 3)})}}));
        params.push(obj({{"label", Json(Json::Array{Json(2), Json(3)})}}));          // inside a pair: rounded down
        params.push(obj({{"label", Json(Json::Array{Json(1 << 30), Json(0)})}}));    // past the end; reversed
        const std::uint64_t before = signatureUnitsScanned();
        const auto h = wb::code::detail::toSignatureHelp(
            obj({{"signatures", Json(Json::Array{obj({{"label", label}, {"parameters", params}})})}}));
        const std::uint64_t scanned = signatureUnitsScanned() - before;
        CHECK(scanned <= label.size() + 2 * 5002);
        CHECK(scanned >= label.size());  // it is counted
        REQUIRE(h);
        const auto& ps = h->signatures[0].parameters;
        REQUIRE(ps.size() == 5002);
        CHECK(ps[0].begin == 6 * 4999);
        CHECK(ps[0].end == 6 * 4999 + 5);
        CHECK(ps[4999].begin == 0);
        CHECK(ps[4999].end == 5);
        CHECK(ps[5000].begin == 1);
        CHECK(ps[5000].end == 5);
        CHECK(ps[5001].begin == 0);
        CHECK(ps[5001].end == label.size());
    }
    SUBCASE("string labels") {
        // 5 000 string labels, each searched on from the previous one's end; one that is not in
        // the label ends the search (later string labels get no range), so a label is read at
        // most twice in all (counted: a search per parameter from the start would be about
        // 5 000 x 20 000 bytes).
        std::string label = "f(";
        Json params = Json::array();
        for (int i = 0; i < 5000; ++i) {
            const std::string name = "p" + std::to_string(i);
            label += (i ? ", " : "") + name;
            params.push(obj({{"label", name}}));
        }
        label += ")";
        params.push(obj({{"label", "missing"}}));
        params.push(obj({{"label", "p1"}}));
        const std::uint64_t before = signatureUnitsScanned();
        const auto h = wb::code::detail::toSignatureHelp(
            obj({{"signatures", Json(Json::Array{obj({{"label", label}, {"parameters", params}})})}}));
        const std::uint64_t scanned = signatureUnitsScanned() - before;
        std::size_t needles = 0;
        for (const Json& p : params.asArray()) needles += p["label"].asString().size();
        CHECK(scanned <= 2 * label.size() + needles + params.size());
        CHECK(scanned >= label.size());
        REQUIRE(h);
        const auto& ps = h->signatures[0].parameters;
        REQUIRE(ps.size() == 5002);
        CHECK(ps[0].begin == 2);
        CHECK(ps[0].end == 4);
        CHECK(ps[1].begin == 6);  // "p1", not the "p1" inside a later "p10"
        CHECK(label.substr(ps[4999].begin, ps[4999].end - ps[4999].begin) == "p4999");
        CHECK(ps[5000].begin == ps[5000].end);
        CHECK(ps[5001].begin == ps[5001].end);
    }
}

// ---- go-to-definition -----------------------------------------------------------------------------

TEST_CASE("definition jumps within the document and reports another uri") {
    SUBCASE("within the document") {
        Features f("local alpha = 1\nprint(alpha)\n");
        f.caret({1, 8});
        REQUIRE(f.ed().goToDefinition());
        REQUIRE(pumpUntil(f.ctx, [&] {
            return f.te.selections() == std::vector<TextSelection>{{{0, 6}, {0, 11}}};
        }));
    }
    SUBCASE("in another uri") {
        FakeLspServer::Options o = options();
        o.definitionUri = "file:///other.lua";
        Features f("local alpha = 1\nprint(alpha)\n", o);
        std::vector<Location> requested;
        f.ed().onDefinitionRequested([&requested](const Location& l) { requested.push_back(l); });
        f.caret({1, 8});
        REQUIRE(f.ed().goToDefinition());
        REQUIRE(pumpUntil(f.ctx, [&] { return !requested.empty(); }));
        CHECK(requested[0].uri == "file:///other.lua");
        CHECK(requested[0].range == TextRange{{1, 4}, {1, 9}});
        CHECK(requested[0].columns == wb::code::ColumnUnits::Utf16);
        CHECK(f.te.caret() == TextPosition{1, 8});
    }
    SUBCASE("toLocations") {
        wb::TextDocument d("a\xF0\x9F\x98\x80" "b\n");
        Json links = Json::array();
        links.push(obj({{"targetUri", kUri}, {"targetRange", lspRange(0, 0, 0, 4)},
                        {"targetSelectionRange", lspRange(0, 3, 0, 4)}}));
        links.push(obj({{"targetUri", "file:///b.lua"}, {"targetRange", lspRange(2, 1, 2, 3)}}));
        const auto ls = wb::code::detail::toLocations(d, kUri, links, false);
        REQUIRE(ls.size() == 2);
        CHECK(ls[0].range == TextRange{{0, 5}, {0, 6}});  // 'b' after the 4-byte emoji
        CHECK(ls[0].columns == wb::code::ColumnUnits::Utf8Bytes);
        CHECK(ls[1].uri == "file:///b.lua");
        CHECK(ls[1].range == TextRange{{2, 1}, {2, 3}});
        CHECK(ls[1].columns == wb::code::ColumnUnits::Utf16);
        CHECK(wb::code::detail::toLocations(d, kUri, obj({{"uri", "file:///c.lua"}, {"range", lspRange(0, 0, 0, 1)}}),
                                            true)[0]
                  .columns == wb::code::ColumnUnits::Utf8Bytes);
    }
}

TEST_CASE("a definition answer after the caret moved is dropped and cancelled") {
    FakeLspServer::Options o = options(kHold);
    o.definitionUri = "file:///other.lua";
    Features f("local alpha = 1\nprint(alpha)\n", o);
    int requested = 0;
    f.ed().onDefinitionRequested([&requested](const Location&) { ++requested; });
    f.caret({1, 8});
    REQUIRE(f.ed().goToDefinition());
    f.key(Key::Right);  // no update between: the reply goes stale before any answer
    REQUIRE(f.requested("textDocument/definition", 1));
    const std::int64_t id = f.ids("textDocument/definition")[0];
    REQUIRE(f.cancelSeen(id));
    f.respond(id, obj({{"uri", "file:///other.lua"}, {"range", lspRange(1, 4, 1, 9)}}));
    REQUIRE(f.lateAnswers(2));
    f.ctx.update(0);
    CHECK(requested == 0);
    CHECK(f.te.caret() == TextPosition{1, 9});
}

// ---- formatting -----------------------------------------------------------------------------------

TEST_CASE("formatting applies the server's edits as one undo step") {
    Features f("a = 1   \nb = 2\t\nc\n");
    f.caret({2, 1});
    REQUIRE(f.ed().formatDocument());
    REQUIRE(pumpUntil(f.ctx, [&] { return f.doc().text() == "a = 1\nb = 2\nc\n"; }));
    const Json params = f.sent("textDocument/formatting")[0];
    const auto& info = *f.ed().documentInfo();
    CHECK(params["options"] == obj({{"tabSize", info.tabSize}, {"insertSpaces", info.insertSpaces}}));
    CHECK(f.te.caret() == TextPosition{2, 1});
    f.te.undo();
    CHECK(f.doc().text() == "a = 1   \nb = 2\t\nc\n");
}

TEST_CASE("a format answer after an edit is dropped") {
    Features f("a = 1   \n\n", options(kHold));
    f.caret({1, 0});
    REQUIRE(f.ed().formatDocument());
    REQUIRE(f.requested("textDocument/formatting", 1));
    const std::int64_t id = f.ids("textDocument/formatting")[0];
    f.type("x");  // the reply goes stale at the change
    REQUIRE(f.cancelSeen(id));
    CHECK(f.ed().stats().formatDropped == 1);
    f.respond(id, Json(Json::Array{obj({{"range", lspRange(0, 5, 0, 8)}, {"newText", ""}})}));
    REQUIRE(f.lateAnswers(2));
    f.ctx.update(0);
    CHECK(f.doc().text() == "a = 1   \nx\n");
}

TEST_CASE("toEdits converts many edits on one long line in one sweep") {
    // 2 000 edits on a 36 000-byte line with astral characters: each lands where its UTF-16
    // column says, and the line is read and walked once (counted: a scan per position would be
    // about 2 000 x 18 000 bytes).
    std::string line;
    for (int i = 0; i < 4000; ++i) line += "ab\xF0\x9F\x98\x80" "cd ";  // 9 bytes, 7 units
    wb::TextDocument d(line + "\n");
    Json edits = Json::array();
    for (int i = 1999; i >= 0; --i)
        edits.push(obj({{"range", lspRange(0, 7 * i + 4, 0, 7 * i + 5)}, {"newText", "X"}}));
    const std::uint64_t before = wb::code::detail::positionUnitsScanned();
    const auto out = wb::code::detail::toEdits(d, edits, false);
    const std::uint64_t scanned = wb::code::detail::positionUnitsScanned() - before;
    CHECK(scanned <= 2 * line.size() + 2 * 4000);
    CHECK(scanned >= line.size() / 2);  // it is counted
    REQUIRE(out.size() == 2000);
    CHECK(out[0].range == TextRange{{0, 9 * 1999 + 6}, {0, 9 * 1999 + 7}});
    CHECK(out[1999].range == TextRange{{0, 6}, {0, 7}});
    CHECK(out[1999].text == "X");
}

// ---- lifetime -------------------------------------------------------------------------------------

TEST_CASE("destroying the CodeEditor with requests in flight drops their answers") {
    Features f("alpha  \n\n", options(kHold));
    f.caret({1, 0});
    f.type("a");
    REQUIRE(f.ed().formatDocument());
    f.caret({0, 2});
    REQUIRE(f.ed().goToDefinition());
    REQUIRE(f.requested("textDocument/completion", 1));
    REQUIRE(f.requested("textDocument/formatting", 1));
    REQUIRE(f.requested("textDocument/definition", 1));
    std::vector<std::int64_t> ids = {f.ids("textDocument/completion")[0], f.ids("textDocument/formatting")[0],
                                     f.ids("textDocument/definition")[0]};
    SUBCASE("the host keeps the client") {
        f.editor.reset();  // every reply goes stale: each request is cancelled
        for (const std::int64_t id : ids) REQUIRE(f.cancelSeen(id));
        for (const std::int64_t id : ids) f.respond(id, Json());
        REQUIRE(f.lateAnswers(6));
        CHECK(f.client->state() == LspState::Running);
        CHECK(f.doc().text() == "alpha  \na\n");
    }
    SUBCASE("the editor owns the client") {
        const std::weak_ptr<LspClient> w = f.client;
        f.client.reset();
        f.editor.reset();  // the client goes with it; nothing is delivered afterwards
        CHECK(w.expired());
        for (int i = 0; i < 20; ++i) f.ctx.update(0);
        CHECK(f.doc().text() == "alpha  \na\n");
    }
}

// ---- review round 1 -------------------------------------------------------------------------------

namespace {

Json errorAnswer(std::int64_t id, int code) {
    return obj({{"jsonrpc", "2.0"}, {"id", id}, {"error", obj({{"code", code}, {"message", "content modified"}})}});
}

Json signatureAnswer(std::int64_t active) {
    Json sig = obj({{"label", "fn(int a, int b)"},
                    {"parameters", Json(Json::Array{obj({{"label", Json(Json::Array{Json(3), Json(8)})}}),
                                                    obj({{"label", Json(Json::Array{Json(10), Json(15)})}})})}});
    return obj({{"signatures", Json(Json::Array{sig})}, {"activeSignature", 0}, {"activeParameter", active}});
}

// Messages from the fake are delivered in order: a scripted window/logMessage after a message,
// once logged, shows the earlier one was handled.
struct Barrier {
    Features& f;
    int seen = 0;
    wb::ScopedConnection conn;
    explicit Barrier(Features& features) : f(features) {
        conn = f.client->logged.connect([this](wb::code::LspMessageType, std::string_view m) {
            if (m == "barrier") ++seen;
        });
    }
    bool pass() {
        const int want = seen + 1;
        f.server.sendFromServer(obj({{"jsonrpc", "2.0"},
                                     {"method", "window/logMessage"},
                                     {"params", obj({{"type", 4}, {"message", "barrier"}})}}));
        return pumpUntil(f.ctx, [&] { return seen >= want; });
    }
};

// A host service offering definitions, answered by the test.
struct DefinitionService final : wb::code::LanguageService {
    std::vector<wb::code::Reply<std::vector<Location>>> replies;
    std::string_view name() const override { return "host"; }
    unsigned features() const override { return wb::code::FeatureDefinition; }
    void definition(const wb::code::Request&, wb::code::Reply<std::vector<Location>> reply) override {
        replies.push_back(std::move(reply));
    }
};

}  // namespace

TEST_CASE("markdownToPlain stays linear on unclosed links and code spans") {
    using wb::code::detail::markdownToPlain;
    using wb::code::detail::markdownUnitsScanned;
    const std::size_t n = std::size_t{1} << 20;
    const auto linear = [](const std::string& in, std::string_view expected) {
        const std::uint64_t before = markdownUnitsScanned();
        const std::string out = markdownToPlain(in, nullptr);
        const std::uint64_t scanned = markdownUnitsScanned() - before;
        CHECK(scanned >= in.size());       // it is counted
        CHECK(scanned <= 4 * in.size() + 16);  // a search per '[' would be about n * n / 2
        CHECK(out == expected);
    };
    const std::string brackets(n, '[');
    linear(brackets, brackets);
    std::string empties;
    while (empties.size() < n) empties += "[](";
    linear(empties, empties);
    // Backtick runs of growing lengths, none closed: dropped, the text between them kept.
    std::string ticks, kept;
    for (std::size_t len = 1; ticks.size() < n; ++len) {
        ticks.append(len, '`');
        ticks += 'a';
        kept += 'a';
    }
    linear(ticks, kept);
    // Closed spans and links still convert.
    CHECK(markdownToPlain("`a` and ``b`c`` [x](y) [z", nullptr) == "a and b`c x [z");
    // A run whose first backtick is escaped: the rest of it opens a code span (CommonMark).
    CHECK(markdownToPlain("\\``**x**`", nullptr) == "`**x**");
    CHECK(markdownToPlain("\\``[l](u)`", nullptr) == "`[l](u)");
    CHECK(markdownToPlain("\\```a``b", nullptr) == "`ab");
}

TEST_CASE("an error answer keeps a shown completion list and signature hint") {
    Features f("\n", options(kHold));
    Barrier barrier(f);
    f.caret({0, 0});
    f.type("a");
    REQUIRE(f.requested("textDocument/completion", 1));
    f.respond(f.ids("textDocument/completion")[0], labelsList({"alpha", "alphabet"}, true));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionOpen(); }));
    f.type("l");  // incomplete: asked again; the server answers ContentModified
    REQUIRE(f.requested("textDocument/completion", 2));
    f.server.sendFromServer(errorAnswer(f.ids("textDocument/completion")[1], -32801));
    REQUIRE(barrier.pass());
    CHECK(f.ed().completionOpen());
    CHECK(f.ed().completionLabels() == Labels{"alpha", "alphabet"});
    f.key(Key::Escape);
    f.type("(");
    REQUIRE(f.requested("textDocument/signatureHelp", 1));
    f.respond(f.ids("textDocument/signatureHelp")[0], signatureAnswer(0));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().signatureOpen(); }));
    f.type("1");  // asked again; the server answers with an error
    REQUIRE(f.requested("textDocument/signatureHelp", 2));
    f.server.sendFromServer(errorAnswer(f.ids("textDocument/signatureHelp")[1], -32801));
    REQUIRE(barrier.pass());
    CHECK(f.ed().signatureOpen());
    CHECK(activeParameter(f.win) == "int a");
    // Hover, definition and formatting errors still answer empty, so their rounds end.
    REQUIRE(f.ed().formatDocument());
    REQUIRE(f.requested("textDocument/formatting", 1));
    f.server.sendFromServer(errorAnswer(f.ids("textDocument/formatting")[0], -32801));
    REQUIRE(barrier.pass());
    CHECK(f.doc().lineText(0) == "al(1");
}

TEST_CASE("a request in flight when the client fails ends a round shared with another service") {
    wb::code::test::ManualClock clock;
    wb::code::test::ConfigHook hook([&clock](wb::code::detail::RpcConfig& rc) {
        rc.now = clock.fn();
        rc.requestTimeoutSeconds = 5;
    });
    Features f("local alpha = 1\nprint(alpha)\n", options(kHold));
    auto host = std::make_shared<DefinitionService>();
    f.ed().addService(host, -1);  // below the client: its answer waits for the client's
    f.caret({1, 8});
    REQUIRE(f.ed().goToDefinition());
    REQUIRE(f.requested("textDocument/definition", 1));
    REQUIRE(host->replies.size() == 1);
    host->replies[0](std::vector<Location>{{kUri, {{0, 6}, {0, 11}}}});
    f.ctx.update(0);
    CHECK(f.te.caret() == TextPosition{1, 8});  // still waiting for the client
    const auto jumped = [&] { return f.te.selections() == std::vector<TextSelection>{{{0, 6}, {0, 11}}}; };
    SUBCASE("the client fails") {
        f.server.sendRawFromServer("Content-Length: abc\r\n\r\n{}");
        REQUIRE(pumpUntil(f.ctx, [&] { return f.client->state() == LspState::Failed; }));
        REQUIRE(pumpUntil(f.ctx, jumped));
    }
    SUBCASE("the request times out") {
        clock.advance(6);
        REQUIRE(pumpUntil(f.ctx, jumped));
        CHECK(f.client->state() == LspState::Running);
        CHECK(f.cancelSeen(f.ids("textDocument/definition")[0]));
    }
    SUBCASE("the client shuts down") {
        f.client->shutdown();
        CHECK(f.te.caret() == TextPosition{1, 8});  // not from inside the command
        REQUIRE(pumpUntil(f.ctx, jumped));
    }
    SUBCASE("the editor went first") {
        f.editor.reset();  // its replies are stale: nothing reaches it
        f.server.sendRawFromServer("Content-Length: abc\r\n\r\n{}");
        REQUIRE(pumpUntil(f.ctx, [&] { return f.client->state() == LspState::Failed; }));
        f.ctx.update(0);
    }
}

TEST_CASE("isRetrigger resets when the hint closes") {
    Features f("\n\n", options(kHold));
    f.caret({0, 0});
    f.type("(");
    REQUIRE(f.requested("textDocument/signatureHelp", 1));
    f.respond(f.ids("textDocument/signatureHelp")[0], signatureAnswer(0));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().signatureOpen(); }));
    f.type("1");  // the hint shows: a retrigger
    REQUIRE(f.requested("textDocument/signatureHelp", 2));
    CHECK(f.sent("textDocument/signatureHelp")[1]["context"]["isRetrigger"].asBool());
    f.respond(f.ids("textDocument/signatureHelp")[1], signatureAnswer(0));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().signatureOpen(); }));
    SUBCASE("Escape") {
        f.key(Key::Escape);
        CHECK_FALSE(f.ed().signatureOpen());
        f.caret({1, 0});
    }
    SUBCASE("the caret leaves the line") {
        f.key(Key::Down);
        CHECK_FALSE(f.ed().signatureOpen());
    }
    f.type("g");
    f.type("(");
    REQUIRE(f.requested("textDocument/signatureHelp", 3));
    const Json context = f.sent("textDocument/signatureHelp")[2]["context"];
    CHECK(context == obj({{"triggerKind", 2}, {"triggerCharacter", "("}, {"isRetrigger", false}}));
}

TEST_CASE("additional edits past the per-item cap are dropped and counted") {
    const auto item = [](std::size_t edits) {
        Json extra = Json::array();
        for (std::size_t k = 0; k < edits; ++k)
            extra.push(obj({{"range", lspRange(1, 0, 1, 0)}, {"newText", "x"}}));
        return obj({{"label", "alpha"}, {"additionalTextEdits", std::move(extra)}});
    };
    {
        wb::TextDocument d("a\n\n");
        std::size_t cut = 0;
        const auto r = wb::code::detail::toCompletion(d, Json(Json::Array{item(150)}), false, true, 10, &cut);
        REQUIRE(r.items.size() == 1);
        CHECK(r.items[0].additionalEdits.size() == wb::code::detail::kMaxAdditionalEdits);
        CHECK(cut == 150 - wb::code::detail::kMaxAdditionalEdits);
    }
    Features f("\n\n", options(kHold));
    f.caret({0, 0});
    f.type("a");
    REQUIRE(f.requested("textDocument/completion", 1));
    f.respond(f.ids("textDocument/completion")[0], Json(Json::Array{item(150)}));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionOpen(); }));
    CHECK(f.client->stats().truncated == 150 - wb::code::detail::kMaxAdditionalEdits);
}

TEST_CASE("a newer request in the same session cancels the pending one") {
    Features f("\n", options(kHold));
    f.caret({0, 0});
    f.type("a");
    REQUIRE(f.requested("textDocument/completion", 1));
    f.respond(f.ids("textDocument/completion")[0], labelsList({"alpha", "alphabet"}, true));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionOpen(); }));
    f.type("l");  // incomplete: asked again, pending
    REQUIRE(f.requested("textDocument/completion", 2));
    const std::int64_t pending = f.ids("textDocument/completion")[1];
    CHECK(f.client->stats().cancelled == 0);
    const std::uint64_t stale = f.ed().stats().staleReplies;
    // The next character asks again in the same session: the new request supersedes the
    // pending one, whose on-stale callback sends the cancel within this keystroke.
    f.type("p");
    CHECK(f.client->stats().cancelled == 1);
    CHECK(f.ed().stats().staleReplies == stale + 1);
    CHECK(f.ed().completionOpen());  // the session goes on
    REQUIRE(f.requested("textDocument/completion", 3));
    const std::int64_t newer = f.ids("textDocument/completion")[2];
    REQUIRE(f.cancelSeen(pending));
    CHECK_FALSE(f.cancelled(newer));
}

// ---- review round 2 -------------------------------------------------------------------------------

namespace {

// A host service offering signature help, answered by the test.
struct SignatureService final : wb::code::LanguageService {
    std::vector<wb::code::Reply<std::optional<wb::code::SignatureHelpInfo>>> replies;
    std::string_view name() const override { return "host"; }
    unsigned features() const override { return wb::code::FeatureSignatureHelp; }
    std::string signatureTriggers(const wb::code::DocumentInfo&) const override { return "(,"; }
    void signatureHelp(const wb::code::Request&,
                       wb::code::Reply<std::optional<wb::code::SignatureHelpInfo>> reply) override {
        replies.push_back(std::move(reply));
    }
    void answer() {
        wb::code::SignatureHelpInfo info;
        info.signatures.push_back({});
        info.signatures.back().label = "host(x)";
        replies.back()(std::move(info));
    }
};

std::string hintText(wb::Window& w) {
    wb::Popup* p = popupTagged(w, "code-signature");
    if (!p || !p->isOpen()) return {};
    std::string all;
    for (const std::string& t : shownTexts(*p)) all += t;
    return all;
}

}  // namespace

TEST_CASE("an error answer with nothing of the client's showing lets another service's answer show") {
    Features f("\n\n", options(kHold));
    Barrier barrier(f);
    auto host = std::make_shared<SignatureService>();
    f.ed().addService(host, -1);  // below the client: its hint waits for the client's answer
    f.caret({0, 0});
    f.type("(");
    REQUIRE(f.requested("textDocument/signatureHelp", 1));
    REQUIRE(host->replies.size() == 1);
    host->answer();
    f.ctx.update(0);
    CHECK_FALSE(f.ed().signatureOpen());  // waiting for the client
    // Nothing of the client's shows: its error answer is an empty one, and the host's hint shows.
    f.server.sendFromServer(errorAnswer(f.ids("textDocument/signatureHelp")[0], -32801));
    REQUIRE(barrier.pass());
    CHECK(f.ed().signatureOpen());
    CHECK(hintText(f.win).find("host(x)") != std::string::npos);
}

TEST_CASE("an error answer while the client's hint shows stays in flight until the client fails") {
    Features f("\n\n", options(kHold));
    Barrier barrier(f);
    auto host = std::make_shared<SignatureService>();
    f.ed().addService(host, -1);
    f.caret({0, 0});
    f.type("(");
    REQUIRE(f.requested("textDocument/signatureHelp", 1));
    host->answer();
    f.respond(f.ids("textDocument/signatureHelp")[0], signatureAnswer(0));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().signatureOpen(); }));
    CHECK(activeParameter(f.win) == "int a");  // the client's hint (higher priority)
    f.type("1");  // both asked again; the host answers, the client answers an error
    REQUIRE(f.requested("textDocument/signatureHelp", 2));
    REQUIRE(host->replies.size() == 2);
    host->answer();
    f.server.sendFromServer(errorAnswer(f.ids("textDocument/signatureHelp")[1], -32801));
    REQUIRE(barrier.pass());
    CHECK(f.ed().signatureOpen());
    CHECK(activeParameter(f.win) == "int a");  // the client's hint stays
    // The client fails: its request still in flight is answered empty, so the round ends with
    // the host's hint.
    f.server.sendRawFromServer("Content-Length: abc\r\n\r\n{}");
    REQUIRE(pumpUntil(f.ctx, [&] { return f.client->state() == LspState::Failed; }));
    REQUIRE(pumpUntil(f.ctx, [&] { return hintText(f.win).find("host(x)") != std::string::npos; }));
}
