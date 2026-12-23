// LspClient's document sync (didOpen, didChange, didClose; incremental UTF-16 and UTF-8 ranges and
// versions) and its diagnostics, driven by real CodeEditors over a FakeTransport. The fake server
// keeps a mirror of every open document (applying ranges in its encoding) and publishes a
// "bad word" warning on each `bad` after every sync. Every wait is a counted condition or a hang
// guard (pumpUntil / waitUntil); nothing depends on time passing.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "fake_lsp_server.hpp"
#include "fake_transport.hpp"
#include "lsp_fixture.hpp"
#include "lsp_sync.hpp"
#include "test_support.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

using wb::TextPosition;
using wb::TextRange;
using wb::code::CodeEditor;
using wb::code::CodeOptions;
using wb::code::Diagnostic;
using wb::code::Json;
using wb::code::LspClient;
using wb::code::LspServerConfig;
using wb::code::LspState;
using wb::code::Severity;
using wb::code::test::FakeLspServer;
using wb::code::test::FakeServerLink;
using wb::code::test::FakeTransport;
using wb::code::test::pumpUntil;
using wb::code::test::waitUntil;

namespace {

constexpr const char* kUri = "file:///a.lua";

Json obj(std::initializer_list<std::pair<std::string, Json>> members) {
    Json j = Json::object();
    for (const auto& [k, v] : members) j.set(k, v);
    return j;
}

Json pos(std::int64_t line, std::int64_t character) { return obj({{"line", line}, {"character", character}}); }

Json lspRange(std::int64_t l0, std::int64_t c0, std::int64_t l1, std::int64_t c1) {
    return obj({{"start", pos(l0, c0)}, {"end", pos(l1, c1)}});
}

// A scripted textDocument/publishDiagnostics (no version when `version` is negative).
Json publish(std::string_view uri, std::int64_t version, Json diagnostics) {
    Json params = obj({{"uri", uri}, {"diagnostics", std::move(diagnostics)}});
    if (version >= 0) params.set("version", version);
    return obj({{"jsonrpc", "2.0"}, {"method", "textDocument/publishDiagnostics"}, {"params", std::move(params)}});
}

Json diagnostic(Json range, std::string message, int severity = 2) {
    return obj({{"range", std::move(range)}, {"severity", severity}, {"message", std::move(message)}});
}

LspServerConfig fakeConfig() {
    LspServerConfig c;
    c.name = "fake";
    c.languageIds = {"lua"};
    return c;
}

FakeLspServer::Options options(std::string encoding = "utf-16", int sync = 2) {
    FakeLspServer::Options o;
    o.encoding = std::move(encoding);
    o.sync = sync;
    return o;
}

TextRange range(std::size_t l0, std::size_t c0, std::size_t l1, std::size_t c1) { return {{l0, c0}, {l1, c1}}; }

std::vector<wb::TextDecoration> layer(wb::TextEdit& te) {
    const auto span = te.decorations(te.decorationLayer("diagnostics", 10));
    return {span.begin(), span.end()};
}

// A window with a TextEdit, a CodeEditor on kUri (language "lua") and an LspClient over a
// FakeTransport added to it as a service.
struct Sync {
    std::string uri = kUri;
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::Column& column;
    wb::TextEdit& te;
    std::unique_ptr<CodeEditor> editor;
    FakeServerLink server;
    std::shared_ptr<LspClient> client;
    // Jobs posted from other threads (the client's I/O thread: drain jobs), counted by the
    // Context's wake hook from before the client starts (a test that sets its own hook stops it).
    std::shared_ptr<std::atomic<int>> ioPosts = std::make_shared<std::atomic<int>>(0);

    explicit Sync(std::string_view text, FakeLspServer::Options o = options(), LspServerConfig cfg = fakeConfig(),
                  std::string documentUri = kUri)
        : Sync(text, std::make_unique<FakeTransport>(std::move(o)), std::move(cfg), std::move(documentUri)) {}
    Sync(std::string_view text, std::unique_ptr<FakeTransport> t, LspServerConfig cfg, std::string documentUri)
        : uri(std::move(documentUri)),
          win(ctx.createWindow({.size = {600, 400}})),
          column(win.root().add<wb::Column>()),
          te(column.add<wb::TextEdit>()),
          server(t->link()) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        te.setText(text);
        te.layout().stretch = 1;
        ctx.update(0);
        editor = std::make_unique<CodeEditor>(te, CodeOptions{.uri = uri, .languageId = "lua"});
        ctx.setWakeHook([n = ioPosts, ui = std::this_thread::get_id()] {
            if (std::this_thread::get_id() != ui) n->fetch_add(1);
        });
        client = LspClient::start(ctx, std::move(t), std::move(cfg));
        editor->addService(client);
    }
    ~Sync() {
        editor.reset();
        client.reset();
    }
    Sync(const Sync&) = delete;
    Sync& operator=(const Sync&) = delete;

    wb::TextDocument& doc() { return te.document(); }
    bool running() { return pumpUntil(ctx, [&] { return client->state() == LspState::Running; }); }

    std::optional<std::string> mirror() const {
        return server.withServer([&](const FakeLspServer& s) -> std::optional<std::string> {
            const auto it = s.mirror().find(uri);
            if (it == s.mirror().end()) return std::nullopt;
            return it->second;
        });
    }
    std::vector<std::string> methods() const {
        return server.withServer([](const FakeLspServer& s) { return s.methods(); });
    }
    std::vector<Json> messages() const {
        return server.withServer([](const FakeLspServer& s) { return s.messages(); });
    }
    // The params of every message with `method`, in order.
    std::vector<Json> sent(std::string_view method) const {
        std::vector<Json> out;
        for (const Json& m : messages())
            if (m["method"].asString() == method) out.push_back(m["params"]);
        return out;
    }
    std::size_t count(std::string_view method) const {
        const auto m = methods();
        return static_cast<std::size_t>(std::count(m.begin(), m.end(), method));
    }
    // The sync messages (didOpen, didChange, didClose) from message index `from` on.
    std::vector<std::string> syncMethods(std::size_t from = 0) const {
        const auto m = methods();
        std::vector<std::string> out;
        for (std::size_t i = from; i < m.size(); ++i)
            if (m[i].starts_with("textDocument/did")) out.push_back(m[i]);
        return out;
    }
    // Pumps until the server's mirror of kUri equals the document.
    bool synced() {
        return pumpUntil(ctx, [&] { return mirror() == te.text(); });
    }
    bool synced(wb::TextEdit& view) {
        return pumpUntil(ctx, [&] { return mirror() == view.text(); });
    }
    // A request through `ed` (completion at its caret), pumped until the server saw it: every
    // sync message the client sends before it has reached the server by then.
    bool barrier(CodeEditor& ed) {
        const std::size_t n = count("textDocument/completion");
        if (!ed.triggerCompletion()) return false;
        return pumpUntil(ctx, [&] { return count("textDocument/completion") > n; });
    }
    bool barrier() { return barrier(*editor); }
    std::int64_t lastVersion() const {
        std::int64_t v = 0;
        for (const Json& m : messages()) {
            const std::string_view method = m["method"].asString();
            if (method == "textDocument/didOpen" || method == "textDocument/didChange")
                v = m["params"]["textDocument"]["version"].asInt();
        }
        return v;
    }

    // A second view: a TextEdit on `document` with a CodeEditor on kUri and the client added.
    struct View {
        wb::TextEdit* te = nullptr;
        std::unique_ptr<CodeEditor> editor;
    };
    View view(std::shared_ptr<wb::TextDocument> document) {
        View v;
        v.te = &column.add<wb::TextEdit>();
        v.te->setDocument(std::move(document));
        v.te->layout().stretch = 1;
        v.editor = std::make_unique<CodeEditor>(*v.te, CodeOptions{.uri = uri, .languageId = "lua"});
        v.editor->addService(client);
        ctx.update(0);
        return v;
    }
};

bool hasWarningOn(const CodeEditor& ed, wb::TextEdit& te, TextRange r) {
    const auto ds = ed.diagnostics();
    if (ds.size() != 1 || ds[0].range != r || ds[0].severity != Severity::Warning || ds[0].message != "bad word")
        return false;
    const auto l = layer(te);
    return l.size() == 1 && l[0].range == r && l[0].cls == "warning";
}

}  // namespace

TEST_CASE("rootUri and workspaceFolders come from rootPath") {
    // P16.8: the root is only a string. Nothing is created there (it stays a non-existent path,
    // so scratch files stay under tests/tmp), and over FakeTransport no process gets it as its
    // working directory.
    LspServerConfig cfg = fakeConfig();
    cfg.rootPath = "/tmp/wb root";
    Sync s("x\n", options(), cfg);
    REQUIRE(s.running());
    const auto init = s.sent("initialize");
    REQUIRE(init.size() == 1);
    CHECK(init[0]["rootUri"].asString() == "file:///tmp/wb%20root");
    CHECK(init[0]["rootPath"].asString() == "/tmp/wb root");
    REQUIRE(init[0]["workspaceFolders"].size() == 1);
    CHECK(init[0]["workspaceFolders"][0]["uri"].asString() == "file:///tmp/wb%20root");
    CHECK(init[0]["workspaceFolders"][0]["name"].asString() == "wb root");
}

TEST_CASE("didOpen sends the text once per uri") {
    Sync s("local x = 1\n");
    // An edit while initialize is in flight: the didOpen carries the text as it is then.
    s.doc().replace(range(0, 0, 0, 0), "-- ");
    REQUIRE(s.running());
    REQUIRE(s.synced());
    const auto opens = s.sent("textDocument/didOpen");
    REQUIRE(opens.size() == 1);
    CHECK(opens[0]["textDocument"]["uri"].asString() == kUri);
    CHECK(opens[0]["textDocument"]["languageId"].asString() == "lua");
    CHECK(opens[0]["textDocument"]["version"].asInt() == 1);
    CHECK(opens[0]["textDocument"]["text"].asString() == "-- local x = 1\n");
    CHECK(s.count("textDocument/didChange") == 0);
    // didOpen comes after initialized.
    const auto m = s.methods();
    CHECK(std::find(m.begin(), m.end(), "initialized") < std::find(m.begin(), m.end(), "textDocument/didOpen"));

    s.doc().replace(range(1, 0, 1, 0), "y");
    REQUIRE(s.synced());
    CHECK(s.count("textDocument/didOpen") == 1);
    CHECK(s.count("textDocument/didChange") == 1);
}

TEST_CASE("two editors on one uri open it once and close it with the last") {
    Sync s("abc\n");
    REQUIRE(s.running());
    auto second = s.view(s.te.sharedDocument());
    REQUIRE(s.synced());
    CHECK(s.client->handles(*second.editor->documentInfo()));
    CHECK(s.count("textDocument/didOpen") == 1);

    s.editor.reset();  // the first editor closes: the uri stays open for the second
    s.doc().replace(range(0, 3, 0, 3), "d");
    REQUIRE(s.synced());
    CHECK(s.count("textDocument/didClose") == 0);
    CHECK(s.count("textDocument/didOpen") == 1);

    second.editor.reset();  // the last one: didClose
    REQUIRE(pumpUntil(s.ctx, [&] { return s.count("textDocument/didClose") == 1; }));
    const auto closes = s.sent("textDocument/didClose");
    CHECK(closes[0]["textDocument"]["uri"].asString() == kUri);
    CHECK_FALSE(s.mirror());
}

TEST_CASE("the server mirror matches after edits around astral characters in utf-16 and utf-8") {
    for (const char* encoding : {"utf-16", "utf-8"}) {
        CAPTURE(encoding);
        Sync s("a\xF0\x9F\x98\x80" "b\xF0\x9F\x98\x80" "c\nnext", options(encoding));
        REQUIRE(s.running());
        CHECK(s.client->positionEncoding() == encoding);
        REQUIRE(s.synced());
        wb::TextDocument& d = s.doc();
        // Typing at several columns: before, between and after the emoji.
        d.replace(range(0, 1, 0, 1), "x");  // a x (emoji) b (emoji) c
        REQUIRE(s.synced());
        d.replace(range(0, 6, 0, 6), "\xC3\xA9");  // after the first emoji
        REQUIRE(s.synced());
        d.replace(range(0, 14, 0, 14), "\xF0\x9F\x8E\x89");  // the line's end
        REQUIRE(s.synced());
        d.replace(range(1, 4, 1, 4), "\xF0\x9F\x98\x80");  // the last line's end
        REQUIRE(s.synced());
        CHECK(s.te.text() == "ax\xF0\x9F\x98\x80\xC3\xA9" "b\xF0\x9F\x98\x80" "c\xF0\x9F\x8E\x89\nnext\xF0\x9F\x98\x80");
        // A deletion spanning the second emoji and the line break, ending mid-line.
        d.replace(range(0, 9, 1, 2), "");
        REQUIRE(s.synced());
        CHECK(s.te.text() == "ax\xF0\x9F\x98\x80\xC3\xA9" "bxt\xF0\x9F\x98\x80");
        // A paste of three lines.
        s.platform.clipboard = "L1 \xF0\x9F\x98\x80\nL2\nL3 \xC3\xA9\n";
        s.te.setSelection({{0, 2}, {0, 2}});
        s.te.paste();
        REQUIRE(s.te.text() != "ax\xF0\x9F\x98\x80\xC3\xA9" "bxt\xF0\x9F\x98\x80");
        REQUIRE(s.synced());
        s.te.undo();
        REQUIRE(s.synced());
        s.te.redo();
        REQUIRE(s.synced());
        CHECK(s.te.text().find("L3 \xC3\xA9\n") != std::string::npos);
    }
}

TEST_CASE("changes of one update go in one didChange in order") {
    Sync s("aaaa\nbbbb\ncccc\ndddd\neeee\n");
    REQUIRE(s.running());
    REQUIRE(s.synced());
    std::vector<wb::TextSelection> carets;
    for (std::size_t line = 0; line < 5; ++line) carets.push_back({{line, 2}, {line, 2}});
    s.te.setSelections(carets, 0);
    s.te.typeText("x");
    REQUIRE(s.synced());
    const auto changes = s.sent("textDocument/didChange");
    REQUIRE(changes.size() == 1);
    CHECK(changes[0]["textDocument"]["uri"].asString() == kUri);
    CHECK(changes[0]["textDocument"]["version"].asInt() == 2);
    const Json& cc = changes[0]["contentChanges"];
    REQUIRE(cc.size() == 5);
    for (std::size_t k = 0; k < 5; ++k) {
        CAPTURE(k);
        const auto line = static_cast<std::int64_t>(4 - k);  // the last caret first
        CHECK(cc[k]["range"] == lspRange(line, 2, line, 2));
        CHECK(cc[k]["text"].asString() == "x");
    }
}

TEST_CASE("a request flushes pending changes first") {
    Sync s("local x\n");
    REQUIRE(s.running());
    REQUIRE(s.synced());
    s.te.focus();
    s.te.setSelection({{1, 0}, {1, 0}});
    s.ctx.update(0);
    const std::size_t from = s.methods().size();
    // Typing and Primary+Space in one update: the request goes out before the flush timer fires.
    s.ctx.queueEvent(s.win.id(), wb::TextInputEvent{"-- "});
    s.ctx.queueEvent(s.win.id(), wb::KeyEvent{wb::Key::Space, true, false, {.ctrl = true}});
    s.ctx.queueEvent(s.win.id(), wb::KeyEvent{wb::Key::Space, false, false, {.ctrl = true}});
    s.ctx.update(0);
    REQUIRE(pumpUntil(s.ctx, [&] { return s.count("textDocument/completion") >= 1; }));
    const auto m = s.methods();
    const auto change = std::find(m.begin() + static_cast<std::ptrdiff_t>(from), m.end(), "textDocument/didChange");
    const auto completion = std::find(m.begin() + static_cast<std::ptrdiff_t>(from), m.end(), "textDocument/completion");
    REQUIRE(change != m.end());
    CHECK(change < completion);
    CHECK(s.mirror() == "local x\n-- ");
    const auto requests = s.sent("textDocument/completion");
    CHECK(requests[0]["position"] == pos(1, 3));
}

TEST_CASE("setText resyncs") {
    SUBCASE("one editor: didClose then didOpen") {
        Sync s("old text\n");
        REQUIRE(s.running());
        REQUIRE(s.synced());
        s.doc().replace(range(0, 0, 0, 0), "an ");
        REQUIRE(s.synced());
        const std::int64_t before = s.lastVersion();
        const std::size_t from = s.methods().size();
        s.te.setText("new text\nline 2\n");
        REQUIRE(s.synced());
        CHECK(s.syncMethods(from) == std::vector<std::string>{"textDocument/didClose", "textDocument/didOpen"});
        const auto opens = s.sent("textDocument/didOpen");
        REQUIRE(opens.size() == 2);
        CHECK(opens[1]["textDocument"]["text"].asString() == "new text\nline 2\n");
        CHECK(opens[1]["textDocument"]["version"].asInt() > before);
    }
    SUBCASE("two editors on one document: one full-text didChange") {
        Sync s("old text\n");
        REQUIRE(s.running());
        auto second = s.view(s.te.sharedDocument());
        REQUIRE(s.synced());
        const std::size_t from = s.methods().size();
        s.te.setText("new text\nline 2\n");
        REQUIRE(s.synced());
        REQUIRE(s.synced(*second.te));
        CHECK(s.syncMethods(from) == std::vector<std::string>{"textDocument/didChange"});
        const auto changes = s.sent("textDocument/didChange");
        REQUIRE(changes.size() == 1);
        const Json& cc = changes[0]["contentChanges"];
        REQUIRE(cc.size() == 1);
        CHECK_FALSE(cc[0].find("range"));
        CHECK(cc[0]["text"].asString() == "new text\nline 2\n");
    }
}

TEST_CASE("setDocument resyncs") {
    Sync s("first\n");
    REQUIRE(s.running());
    REQUIRE(s.synced());
    const auto oldDoc = s.te.sharedDocument();
    const std::int64_t before = s.lastVersion();
    const std::size_t from = s.methods().size();
    auto newDoc = std::make_shared<wb::TextDocument>("second document\n");
    s.te.setDocument(newDoc);
    REQUIRE(pumpUntil(s.ctx, [&] { return s.mirror() == "second document\n"; }));
    CHECK(s.syncMethods(from) == std::vector<std::string>{"textDocument/didClose", "textDocument/didOpen"});
    const auto opens = s.sent("textDocument/didOpen");
    REQUIRE(opens.size() == 2);
    CHECK(opens[1]["textDocument"]["version"].asInt() > before);
    // Edits to the new document reach the mirror; edits to the old one send nothing.
    oldDoc->replace(range(0, 0, 0, 0), "OLD");
    newDoc->replace(range(1, 0, 1, 0), "more");
    REQUIRE(s.synced());
    CHECK(s.mirror() == "second document\nmore");
    for (const Json& m : s.messages()) CHECK(m.dump().find("OLD") == std::string::npos);
}

TEST_CASE("a second document under an open uri is not served") {
    Sync s("one\n");
    REQUIRE(s.running());
    REQUIRE(s.synced());
    auto other = std::make_shared<wb::TextDocument>("bad two\n");
    auto second = s.view(other);
    // Its open waits while the uri is bound to the first document: its CodeEditor's requests
    // reach no server, its edits send nothing and it gets no diagnostics.
    const std::size_t completions = s.count("textDocument/completion");
    second.editor->triggerCompletion();
    other->replace(range(0, 0, 0, 0), "ZZZ");
    s.doc().replace(range(1, 0, 1, 0), "x");
    REQUIRE(s.synced());
    REQUIRE(s.barrier());
    CHECK(s.count("textDocument/completion") == completions + 1);  // the barrier's own
    CHECK(s.count("textDocument/didOpen") == 1);
    CHECK(second.editor->diagnostics().empty());
    for (const Json& m : s.messages()) CHECK(m.dump().find("ZZZ") == std::string::npos);
    // setText on the first editor closes and reopens it at once: the uri stays on its document.
    s.te.setText("reset\n");
    REQUIRE(s.synced());
    s.doc().replace(range(1, 0, 1, 0), "y");
    other->replace(range(0, 0, 0, 0), "Q");
    REQUIRE(s.synced());
    CHECK(second.editor->diagnostics().empty());
    // When the first document's editor goes, the uri follows the waiting document.
    s.editor.reset();
    REQUIRE(pumpUntil(s.ctx, [&] { return s.mirror() == other->text(); }));
    CHECK(s.syncMethods().back() == "textDocument/didOpen");
    CHECK(s.count("textDocument/didClose") == 2);
    REQUIRE(pumpUntil(s.ctx, [&] { return hasWarningOn(*second.editor, *second.te, range(0, 4, 0, 7)); }));
}

TEST_CASE("two editors on one document that both switch to a new document stay synced") {
    for (const bool firstEditorFirst : {true, false}) {
        CAPTURE(firstEditorFirst);
        Sync s("old\n");
        REQUIRE(s.running());
        auto second = s.view(s.te.sharedDocument());
        REQUIRE(s.synced());
        auto fresh = std::make_shared<wb::TextDocument>("new bad\n");
        if (firstEditorFirst) {
            s.te.setDocument(fresh);
            second.te->setDocument(fresh);
        } else {
            second.te->setDocument(fresh);
            s.te.setDocument(fresh);
        }
        REQUIRE(pumpUntil(s.ctx, [&] { return s.mirror() == "new bad\n"; }));
        CHECK(s.client->handles(*s.editor->documentInfo()));
        CHECK(s.client->handles(*second.editor->documentInfo()));
        // Both are served: both show the squiggle, and edits reach the server.
        REQUIRE(pumpUntil(s.ctx, [&] {
            return hasWarningOn(*s.editor, s.te, range(0, 4, 0, 7)) &&
                   hasWarningOn(*second.editor, *second.te, range(0, 4, 0, 7));
        }));
        fresh->replace(range(1, 0, 1, 0), "more");
        REQUIRE(s.synced());
        // didClose only with the last editor.
        const std::size_t closes = s.count("textDocument/didClose");
        s.editor.reset();
        fresh->replace(range(1, 4, 1, 4), "!");
        REQUIRE(s.synced(*second.te));
        CHECK(s.count("textDocument/didClose") == closes);
        second.editor.reset();
        REQUIRE(pumpUntil(s.ctx, [&] { return s.count("textDocument/didClose") == closes + 1; }));
        CHECK_FALSE(s.mirror());
    }
}

TEST_CASE("both editors on one uri show the server's squiggles") {
    Sync s("x\n");
    REQUIRE(s.running());
    auto second = s.view(s.te.sharedDocument());
    REQUIRE(s.synced());
    s.doc().replace(range(0, 0, 0, 0), "bad ");
    REQUIRE(pumpUntil(s.ctx, [&] {
        return hasWarningOn(*s.editor, s.te, range(0, 0, 0, 3)) && hasWarningOn(*second.editor, *second.te, range(0, 0, 0, 3));
    }));
}

TEST_CASE("a document compacted mid-session keeps the mirror") {
    Sync s("a\xF0\x9F\x98\x80" "b\nline\n");
    REQUIRE(s.running());
    REQUIRE(s.synced());
    s.doc().replace(range(0, 5, 0, 5), "x");
    REQUIRE(s.synced());
    const std::size_t changes = s.count("textDocument/didChange");
    const std::uint64_t revision = s.doc().revision();
    s.doc().compact();  // emits nothing and keeps the revision
    CHECK(s.doc().revision() == revision);
    s.doc().replace(range(0, 6, 0, 6), "\xC3\xA9");
    REQUIRE(s.synced());
    REQUIRE(s.count("textDocument/didChange") == changes + 1);
    const Json cc = s.sent("textDocument/didChange").back()["contentChanges"];
    REQUIRE(cc.size() == 1);
    CHECK(cc[0]["range"] == lspRange(0, 4, 0, 4));  // ranged, not the full text
}

TEST_CASE("a utf-8 server column inside a code point snaps back") {
    Sync s("caf\xC3\xA9 x\n", options("utf-8"));
    REQUIRE(s.running());
    REQUIRE(s.client->positionEncoding() == "utf-8");
    REQUIRE(s.synced());
    // Byte 4 is the second byte of the e-acute (bytes 3 and 4).
    s.server.sendFromServer(publish(kUri, -1, Json(Json::Array{diagnostic(lspRange(0, 4, 0, 6), "inside")})));
    REQUIRE(pumpUntil(s.ctx, [&] { return s.editor->diagnostics().size() == 1; }));
    CHECK(s.editor->diagnostics()[0].message == "inside");
    CHECK(s.editor->diagnostics()[0].range == range(0, 3, 0, 6));
}

TEST_CASE("Replace All of 1 000 matches is one didChange and the mirror matches") {
    std::string line = "\xF0\x9F\x98\x80 ";  // an astral character first: 2 UTF-16 units
    for (int i = 0; i < 1000; ++i) line += "ab";
    // The rest of the document is large enough that 1 000 ranged changes stay cheaper than the
    // text (else the queue becomes one full-text change; see the next case).
    std::string padding;
    for (int i = 0; i < 1000; ++i) padding += std::string(99, 'p') + "\n";
    Sync s(line + "\nend\n" + padding);
    REQUIRE(s.running());
    REQUIRE(s.synced());
    s.te.setSearch("ab", wb::SearchOptions{.caseSensitive = true});
    REQUIRE(pumpUntil(s.ctx, [&] { return s.te.searchComplete(); }));
    REQUIRE(s.te.searchMatches().size() == 1000);
    const std::size_t changes = s.count("textDocument/didChange");
    const std::uint64_t scanned = s.client->stats().syncUnitsScanned;
    CHECK(s.te.replaceAll("xyz") == 1000);
    REQUIRE(s.synced());
    REQUIRE(s.count("textDocument/didChange") == changes + 1);
    const Json cc = s.sent("textDocument/didChange").back()["contentChanges"];
    REQUIRE(cc.size() == 1000);
    for (std::size_t k = 0; k < 1000; ++k) {
        // Emission order: the last match first. Match i starts at 3 + 2i UTF-16 units.
        const auto start = static_cast<std::int64_t>(3 + 2 * (999 - k));
        if (cc[k]["range"] != lspRange(0, start, 0, start + 2) || cc[k]["text"].asString() != "xyz") {
            FAIL("change " << k << " is " << cc[k].dump());
        }
    }
    // Each change's column is found from the previous one's, never by rescanning the line.
    CHECK(s.client->stats().syncUnitsScanned - scanned <= 4 * line.size());
}

TEST_CASE("undo of a large paste resyncs incrementally") {
    Sync s("start\n");
    REQUIRE(s.running());
    REQUIRE(s.synced());
    std::string paste;
    for (int i = 0; i < 2000; ++i) paste += "pasted line " + std::to_string(i) + "\n";
    s.platform.clipboard = paste;
    s.te.setSelection({{1, 0}, {1, 0}});
    s.te.paste();
    REQUIRE(s.te.document().lineCount() == 2002);
    REQUIRE(s.synced());
    const std::size_t changes = s.count("textDocument/didChange");
    s.te.undo();
    REQUIRE(s.te.text() == "start\n");
    REQUIRE(s.synced());
    REQUIRE(s.count("textDocument/didChange") == changes + 1);
    const Json cc = s.sent("textDocument/didChange").back()["contentChanges"];
    REQUIRE(cc.size() >= 1);
    for (const Json& c : cc.asArray()) CHECK(c.find("range"));
}

TEST_CASE("full sync sends the whole text each flush") {
    Sync s("abc\n", options("utf-16", 1));
    REQUIRE(s.running());
    REQUIRE(s.synced());
    for (int i = 0; i < 2; ++i) {
        s.doc().replace(range(0, 1, 0, 1), "x");
        REQUIRE(s.synced());
        const Json cc = s.sent("textDocument/didChange").back()["contentChanges"];
        REQUIRE(cc.size() == 1);
        CHECK_FALSE(cc[0].find("range"));
        CHECK(cc[0]["text"].asString() == s.te.text());
    }
    CHECK(s.count("textDocument/didChange") == 2);
}

TEST_CASE("sync none sends nothing") {
    Sync s("abc\n", options("utf-16", 0));
    REQUIRE(s.running());
    s.doc().replace(range(0, 1, 0, 1), "x");
    REQUIRE(s.barrier());
    s.te.setText("other\n");
    REQUIRE(s.barrier());
    CHECK(s.syncMethods().empty());
}

TEST_CASE("diagnostics land as squiggles and follow later versions") {
    Sync s("top\nx\n");
    std::vector<std::vector<Diagnostic>> seen;
    s.editor->onDiagnosticsChanged([&] { seen.push_back(s.editor->diagnostics()); });
    REQUIRE(s.running());
    REQUIRE(s.synced());
    s.doc().replace(range(1, 0, 1, 0), "bad ");
    REQUIRE(pumpUntil(s.ctx, [&] { return hasWarningOn(*s.editor, s.te, range(1, 0, 1, 3)); }));
    const std::int64_t v = s.lastVersion();
    const std::uint64_t stale = s.client->stats().stale;

    // An edit made before an older version's publish arrives: that publish is mapped forward
    // through it (the squiggle stays on `bad`, moved by the edit).
    s.doc().replace(range(1, 0, 1, 0), "yy ");
    // The publish reaches the client before the edit is flushed: wait (with no update) until
    // its drain job was posted, so the next update delivers it before the flush timer fires (a
    // later publish for the uri could otherwise replace it in the inbox).
    const auto posts = std::make_shared<std::atomic<int>>(0);
    s.ctx.setWakeHook([posts] { posts->fetch_add(1); });
    s.server.sendFromServer(publish(kUri, v, Json(Json::Array{diagnostic(lspRange(1, 0, 1, 3), "old")})));
    REQUIRE(waitUntil([&] { return posts->load() >= 1; }));
    s.ctx.setWakeHook({});
    s.ctx.update(0);
    REQUIRE(s.editor->diagnostics().size() == 1);
    CHECK(s.editor->diagnostics()[0].message == "old");
    CHECK(s.editor->diagnostics()[0].range == range(1, 3, 1, 6));
    // The newer version's publish replaces it.
    REQUIRE(pumpUntil(s.ctx, [&] { return hasWarningOn(*s.editor, s.te, range(1, 3, 1, 6)) && s.lastVersion() == v + 1; }));
    CHECK(s.client->stats().stale == stale);

    // A version older than the map's window (300 flushes old) is dropped and counted stale.
    const std::int64_t ancient = s.lastVersion();
    for (int i = 0; i < 300; ++i) {
        s.doc().replace(range(0, 0, 0, 0), "z");
        REQUIRE(s.synced());
    }
    REQUIRE(s.lastVersion() == ancient + 300);
    REQUIRE(pumpUntil(s.ctx, [&] { return hasWarningOn(*s.editor, s.te, range(1, 3, 1, 6)); }));
    seen.clear();
    s.server.sendFromServer(publish(kUri, ancient, Json(Json::Array{diagnostic(lspRange(1, 0, 1, 3), "ancient")})));
    REQUIRE(pumpUntil(s.ctx, [&] { return s.client->stats().stale == stale + 1; }));
    CHECK(seen.empty());
    CHECK(hasWarningOn(*s.editor, s.te, range(1, 3, 1, 6)));
}

TEST_CASE("a revision gap resyncs the full text") {
    Sync s("abc\n");
    REQUIRE(s.running());
    REQUIRE(s.synced());
    // A changed handler connected before the client's (the client connects when it is opened,
    // so it is opened again after this one).
    int throws = 1;
    wb::ScopedConnection host = s.doc().changed.connect([&](const wb::TextChange&) {
        if (throws > 0) {
            --throws;
            throw std::runtime_error("host handler");
        }
    });
    s.editor->removeService(*s.client);
    s.editor->addService(s.client);
    REQUIRE(pumpUntil(s.ctx, [&] { return s.count("textDocument/didOpen") == 2 && s.mirror() == s.te.text(); }));
    const std::size_t changes = s.count("textDocument/didChange");
    CHECK_THROWS_AS(s.doc().replace(range(0, 0, 0, 0), "1"), std::runtime_error);  // the client misses it
    s.doc().replace(range(0, 4, 0, 4), "2");
    REQUIRE(s.synced());
    REQUIRE(s.count("textDocument/didChange") == changes + 1);
    const Json cc = s.sent("textDocument/didChange").back()["contentChanges"];
    REQUIRE(cc.size() == 1);
    CHECK_FALSE(cc[0].find("range"));
    CHECK(cc[0]["text"].asString() == "1abc2\n");
    // Then ranged again.
    s.doc().replace(range(1, 0, 1, 0), "3");
    REQUIRE(s.synced());
    CHECK(s.sent("textDocument/didChange").back()["contentChanges"][0].find("range"));
}

TEST_CASE("server positions past the end are clamped") {
    Sync s("ab\ncd\n");
    REQUIRE(s.running());
    REQUIRE(s.synced());
    s.server.sendFromServer(publish(kUri, -1, Json(Json::Array{diagnostic(lspRange(999, 999, 999, 999), "far", 1),
                                                               diagnostic(lspRange(1, 999, 1, 1000), "eol", 1)})));
    REQUIRE(pumpUntil(s.ctx, [&] { return s.editor->diagnostics().size() == 2; }));
    for (const Diagnostic& d : s.editor->diagnostics()) {
        CAPTURE(d.message);
        if (d.message == "far") CHECK(d.range == TextRange{s.doc().endPosition(), s.doc().endPosition()});
        if (d.message == "eol") CHECK(d.range == range(1, 2, 1, 2));
        CHECK(d.severity == Severity::Error);
    }
}

TEST_CASE("versions strictly increase across undo, redo and setText") {
    Sync s("v\n");
    REQUIRE(s.running());
    REQUIRE(s.synced());
    s.doc().replace(range(0, 1, 0, 1), "1");
    REQUIRE(s.synced());
    s.doc().replace(range(0, 2, 0, 2), "2");
    REQUIRE(s.synced());
    s.te.undo();
    REQUIRE(s.synced());
    s.te.redo();
    REQUIRE(s.synced());
    s.te.setText("other\n");
    REQUIRE(s.synced());
    s.doc().replace(range(0, 0, 0, 0), "x");
    REQUIRE(s.synced());
    std::vector<std::int64_t> versions;
    for (const Json& m : s.messages()) {
        const std::string_view method = m["method"].asString();
        if (method == "textDocument/didOpen" || method == "textDocument/didChange")
            versions.push_back(m["params"]["textDocument"]["version"].asInt());
    }
    REQUIRE(versions.size() >= 7);
    for (std::size_t i = 1; i < versions.size(); ++i) CHECK(versions[i] > versions[i - 1]);
}

TEST_CASE("an editor that joins an open document gets the diagnostics it already has") {
    Sync s("bad\n");
    REQUIRE(s.running());
    REQUIRE(pumpUntil(s.ctx, [&] { return hasWarningOn(*s.editor, s.te, range(0, 0, 0, 3)); }));
    const std::size_t opens = s.count("textDocument/didOpen");
    auto second = s.view(s.te.sharedDocument());
    REQUIRE(pumpUntil(s.ctx, [&] { return hasWarningOn(*second.editor, *second.te, range(0, 0, 0, 3)); }));
    CHECK(hasWarningOn(*s.editor, s.te, range(0, 0, 0, 3)));
    CHECK(s.count("textDocument/didOpen") == opens);  // from the client, not a second didOpen
    // One that joins and goes before the next update is not published to.
    {
        auto& te3 = s.column.add<wb::TextEdit>();
        te3.setDocument(s.te.sharedDocument());
        auto third = std::make_unique<CodeEditor>(te3, CodeOptions{.uri = s.uri, .languageId = "lua"});
        third->addService(s.client);
        third.reset();
    }
    s.ctx.update(0);
    CHECK(hasWarningOn(*second.editor, *second.te, range(0, 0, 0, 3)));
}

TEST_CASE("a client that stops or fails clears its squiggles") {
    SUBCASE("Stopped") {
        Sync s("bad\n");
        REQUIRE(s.running());
        REQUIRE(pumpUntil(s.ctx, [&] { return hasWarningOn(*s.editor, s.te, range(0, 0, 0, 3)); }));
        s.client->shutdown();
        REQUIRE(pumpUntil(s.ctx, [&] { return s.client->state() == LspState::Stopped; }));
        CHECK(s.editor->diagnostics().empty());
        CHECK(layer(s.te).empty());
    }
    SUBCASE("Failed") {
        Sync s("bad\n");
        REQUIRE(s.running());
        auto second = s.view(s.te.sharedDocument());
        REQUIRE(pumpUntil(s.ctx, [&] {
            return hasWarningOn(*s.editor, s.te, range(0, 0, 0, 3)) &&
                   hasWarningOn(*second.editor, *second.te, range(0, 0, 0, 3));
        }));
        s.server.sendRawFromServer("Content-Length: abc\r\n\r\n");
        REQUIRE(pumpUntil(s.ctx, [&] { return s.client->state() == LspState::Failed; }));
        CHECK(s.editor->diagnostics().empty());
        CHECK(second.editor->diagnostics().empty());
        // Nothing more is sent for edits.
        s.doc().replace(range(0, 0, 0, 0), "x");
        s.ctx.update(0);
        s.ctx.update(0);
        CHECK(s.client->state() == LspState::Failed);
    }
}

TEST_CASE("ranged changes costing more than the text become one full-text change") {
    // 1 000 lines of "a,a,a,a,a,a": 12 KB and 5 000 commas; a 64 KiB message limit.
    std::string text;
    for (int i = 0; i < 1000; ++i) text += "a,a,a,a,a,a\n";
    LspServerConfig cfg = fakeConfig();
    cfg.maxMessageBytes = std::size_t{64} << 10;
    Sync s(text, options(), cfg);
    REQUIRE(s.running());
    REQUIRE(s.synced());
    s.te.setSearch(",", wb::SearchOptions{});
    REQUIRE(pumpUntil(s.ctx, [&] { return s.te.searchComplete(); }));
    const std::size_t changes = s.count("textDocument/didChange");
    CHECK(s.te.replaceAll(";") == 5000);
    REQUIRE(s.synced());
    CHECK(s.client->state() == LspState::Running);
    REQUIRE(s.count("textDocument/didChange") == changes + 1);
    const Json cc = s.sent("textDocument/didChange").back()["contentChanges"];
    REQUIRE(cc.size() == 1);
    CHECK_FALSE(cc[0].find("range"));
    CHECK(s.client->stats().sent < 100);  // no flood of messages either
}

TEST_CASE("a missed last change is flushed without another edit") {
    Sync s("abc\n");
    REQUIRE(s.running());
    REQUIRE(s.synced());
    int throws = 1;
    wb::ScopedConnection host = s.doc().changed.connect([&](const wb::TextChange&) {
        if (throws > 0) {
            --throws;
            throw std::runtime_error("host handler");
        }
    });
    s.editor->removeService(*s.client);  // opened again after the host handler
    s.editor->addService(s.client);
    REQUIRE(pumpUntil(s.ctx, [&] { return s.count("textDocument/didOpen") == 2 && s.mirror() == s.te.text(); }));
    // The edit's only change never reaches the client's changed handler.
    CHECK_THROWS_AS(s.doc().replace(range(0, 3, 0, 3), "!"), std::runtime_error);
    REQUIRE(s.synced());  // no further edit or request
    CHECK(s.mirror() == "abc!\n");
}

TEST_CASE("a throwing stateChanged handler still clears the squiggles") {
    for (const LspState end : {LspState::Failed, LspState::Stopped}) {
        CAPTURE(static_cast<int>(end));
        Sync s("bad\n");
        REQUIRE(s.running());
        REQUIRE(pumpUntil(s.ctx, [&] { return hasWarningOn(*s.editor, s.te, range(0, 0, 0, 3)); }));
        s.client->onStateChanged([end](LspState st) {
            if (st == end) throw std::runtime_error("host stateChanged");
        });
        if (end == LspState::Failed) {
            s.server.sendRawFromServer("Content-Length: abc\r\n\r\n");
        } else {
            s.client->shutdown();
        }
        // Every update may throw the handler's exception (pumpUntil's own would not be caught).
        int thrown = 0;
        REQUIRE(waitUntil([&] {
            try {
                s.ctx.update(0);
            } catch (const std::runtime_error&) {
                ++thrown;
            }
            return s.client->state() == end && thrown == 1;
        }));
        CHECK(s.editor->diagnostics().empty());
        CHECK(layer(s.te).empty());
    }
}

TEST_CASE("an older version's publish lands on the same text after a line was inserted above") {
    Sync s("top\nxx bad bad\n");
    REQUIRE(s.running());
    REQUIRE(pumpUntil(s.ctx, [&] { return s.editor->diagnostics().size() == 2; }));
    const std::int64_t v = s.lastVersion();
    // Enter at the start of line 1 while the server works on version v.
    s.te.focus();
    s.te.setSelection({{1, 0}, {1, 0}});
    s.ctx.update(0);
    s.ctx.queueEvent(s.win.id(), wb::KeyEvent{wb::Key::Enter, true, false, {}});
    s.ctx.queueEvent(s.win.id(), wb::KeyEvent{wb::Key::Enter, false, false, {}});
    // One snapshot, so both baselines are from the same instant (the session is idle here).
    const auto baseline = s.client->stats();
    const std::uint64_t received = baseline.received;
    const std::uint64_t coalesced = baseline.coalesced;
    s.ctx.update(0);  // the Enter (its flush timer fires in this update too)
    REQUIRE(s.te.text() == "top\n\nxx bad bad\n");
    // The server answers that didChange with its own publish for v + 1. Wait (with no update)
    // until the client's I/O thread has read it into the inbox, then send the older one: read
    // after it on the same thread, it replaces it there (coalesced), so the next drain delivers
    // only version v's publish. Waiting for a wake instead raced: a v + 1 publish queued before
    // the hook was set left its drain job pending, and the older one, coalesced into it, posted
    // nothing (test_lsp_sync's timeout under load).
    REQUIRE(waitUntil([&] { return s.client->stats().received > received; }));
    s.server.sendFromServer(publish(kUri, v, Json(Json::Array{diagnostic(lspRange(1, 7, 1, 10), "old")})));
    REQUIRE(waitUntil([&] { return s.client->stats().coalesced > coalesced; }));
    std::vector<std::vector<Diagnostic>> seen;
    s.editor->onDiagnosticsChanged([&] { seen.push_back(s.editor->diagnostics()); });
    REQUIRE(pumpUntil(s.ctx, [&] {
        return std::any_of(seen.begin(), seen.end(), [](const std::vector<Diagnostic>& ds) {
            return ds.size() == 1 && ds[0].message == "old";
        });
    }));
    const auto old = std::find_if(seen.begin(), seen.end(), [](const std::vector<Diagnostic>& ds) {
        return ds.size() == 1 && ds[0].message == "old";
    });
    CHECK((*old)[0].range == range(2, 7, 2, 10));  // on the second `bad`, moved down a line
    CHECK(s.client->stats().stale == 0);
}

TEST_CASE("publishes match the uri as a path") {
    Sync s("x\n", options(), fakeConfig(), "file:///C:/src/a.lua");
    REQUIRE(s.running());
    REQUIRE(s.synced());
    for (const char* uri : {"file:///c%3A/src/a.lua", "file:///c:/src/a.lua", "file:///C%3a/src/a.lua"}) {
        CAPTURE(uri);
        const std::string message = std::string("from ") + uri;
        s.server.sendFromServer(publish(uri, -1, Json(Json::Array{diagnostic(lspRange(0, 0, 0, 1), message)})));
        REQUIRE(pumpUntil(s.ctx, [&] {
            const auto ds = s.editor->diagnostics();
            return ds.size() == 1 && ds[0].message == message;
        }));
    }
    // Another path is not this document.
    s.server.sendFromServer(publish("file:///C:/src/b.lua", -1, Json(Json::Array{diagnostic(lspRange(0, 0, 0, 1), "other")})));
    s.server.sendFromServer(publish("file:///C:/src/a.lua", -1, Json(Json::Array{diagnostic(lspRange(0, 0, 0, 1), "last")})));
    REQUIRE(pumpUntil(s.ctx, [&] {
        const auto ds = s.editor->diagnostics();
        return ds.size() == 1 && ds[0].message == "last";
    }));
}

TEST_CASE("converting many diagnostics on one long line reads the line once") {
    // 2 000 groups of "ab", an emoji and a space: 5 UTF-16 units, 7 bytes each.
    std::string line;
    for (int i = 0; i < 2000; ++i) line += "ab\xF0\x9F\x98\x80 ";
    for (const char* encoding : {"utf-16", "utf-8"}) {
        for (const bool older : {false, true}) {
            CAPTURE(encoding);
            CAPTURE(older);
            // A fake that keeps its mirror but publishes nothing of its own (no publish of a
            // later version replaces the scripted one).
            FakeLspServer::Options o = options(encoding);
            o.mode = "ignore-shutdown";
            Sync s(line + "\nend\n", o);
            REQUIRE(s.running());
            REQUIRE(s.synced());
            const std::int64_t v = s.lastVersion();
            // An older version: one edit since, on another line (its columns are found through
            // the change log, then the sink maps them forward).
            if (older) s.doc().replace(range(1, 0, 1, 0), "x");
            Json diagnostics = Json::array();
            for (int k = 1999; k >= 0; --k) {  // unsorted on purpose
                const int c = encoding == std::string("utf-16") ? 5 * k : 7 * k;
                diagnostics.push(diagnostic(lspRange(0, c, 0, c + 2), "d" + std::to_string(k)));
            }
            const std::uint64_t scanned = wb::code::detail::diagnosticUnitsScanned();
            s.server.sendFromServer(publish(kUri, v, std::move(diagnostics)));
            REQUIRE(pumpUntil(s.ctx, [&] { return s.editor->diagnostics().size() == 2000; }));
            const std::uint64_t used = wb::code::detail::diagnosticUnitsScanned() - scanned;
            CHECK(used <= 3 * (line.size() + 4000));
            const auto ds = s.editor->diagnostics();
            for (std::size_t k = 0; k < ds.size(); k += 250) {
                CAPTURE(k);
                CHECK(ds[k].range == range(0, 7 * k, 0, 7 * k + 2));
            }
        }
    }
}

TEST_CASE("an open waiting when the bound editor closes before Running gets one didOpen") {
    Sync s("one\n");
    // Still Starting (no update since start): the uri is bound to the first document, not sent.
    auto d2 = std::make_shared<wb::TextDocument>("two\n");
    wb::TextEdit& te2 = s.column.add<wb::TextEdit>();
    te2.setDocument(d2);
    auto editor2 = std::make_unique<CodeEditor>(te2, CodeOptions{.uri = kUri, .languageId = "lua"});
    editor2->addService(s.client);  // waits: the uri is bound to the first document
    // The initialize answer is in the inbox and its drain job posted ...
    REQUIRE(waitUntil([&] { return s.ioPosts->load() >= 1; }));
    // ... before the bound editor goes: the bind job is posted after it, so Running comes first.
    s.editor.reset();
    s.ctx.update(0);  // the drain (initialize: Running, didOpen for what is bound), then the bind job
    REQUIRE(s.client->state() == LspState::Running);
    REQUIRE(pumpUntil(s.ctx, [&] { return s.mirror() == "two\n"; }));
    REQUIRE(s.barrier(*editor2));  // everything sent so far has reached the server
    CHECK(s.syncMethods() == std::vector<std::string>{"textDocument/didOpen"});
    const auto opens = s.sent("textDocument/didOpen");
    REQUIRE(opens.size() == 1);
    CHECK(opens[0]["textDocument"]["text"].asString() == "two\n");
    CHECK(opens[0]["textDocument"]["version"].asInt() == 1);
    editor2.reset();
    REQUIRE(pumpUntil(s.ctx, [&] { return !s.mirror(); }));
    CHECK(s.syncMethods() == std::vector<std::string>{"textDocument/didOpen", "textDocument/didClose"});
}
