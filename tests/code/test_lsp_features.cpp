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
    Features f("x = 1\n\n");
    f.caret({1, 0});
    f.type("a");
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionOpen(); }));
    CHECK(f.ed().completionLabels() == Labels{"alpha", "alphabet"});
    f.type("l");
    CHECK(f.ed().completionLabels() == Labels{"alpha", "alphabet"});
    // Asked again at the current revision, so the answer keeps the items' text edits over "al".
    REQUIRE(f.ed().triggerCompletion());
    REQUIRE(f.requested("textDocument/completion", 2));
    const Json last = f.sent("textDocument/completion").back();
    CHECK(last["position"] == pos(1, 2));
    REQUIRE(pumpUntil(f.ctx, [&] { return f.client->stats().itemsConverted >= 4; }));
    REQUIRE(f.ed().completionLabels() == Labels{"alpha", "alphabet"});
    f.key(Key::Enter);
    CHECK(f.doc().lineText(1) == "alpha");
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
    Features f("\n");
    f.caret({0, 0});
    // Both characters before any answer (answers are delivered only by updates).
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"a"});
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"l"});
    f.ctx.update(0);
    REQUIRE(pumpUntil(f.ctx, [&] { return f.ed().completionOpen(); }));
    CHECK(f.ids("textDocument/completion").size() == 1);
    CHECK(f.sent("textDocument/completion")[0]["position"] == pos(0, 1));
    CHECK(f.ed().completionLabels() == Labels{"alpha", "alphabet"});
    // The answer's text edits cover "a" only; asked at an older revision they are dropped, and
    // the accept replaces the word before the caret.
    f.key(Key::Enter);
    CHECK(f.doc().lineText(0) == "alpha");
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
    // column says.
    std::string line;
    for (int i = 0; i < 4000; ++i) line += "ab\xF0\x9F\x98\x80" "cd ";  // 9 bytes, 7 units
    wb::TextDocument d(line + "\n");
    Json edits = Json::array();
    for (int i = 1999; i >= 0; --i)
        edits.push(obj({{"range", lspRange(0, 7 * i + 4, 0, 7 * i + 5)}, {"newText", "X"}}));
    const auto out = wb::code::detail::toEdits(d, edits, false);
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
