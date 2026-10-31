// Opt-in runs against real language servers (WB_TEST_REAL_LSP=1): each standard server that is
// installed must start on a scratch project, answer a completion request and shut down. Without
// the variable, or for a server that is not installed, the case only reports a MESSAGE: no test
// ever requires a language server.

#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

#include <SDL3/SDL.h>

#include "lsp_fixture.hpp"
#include "scratch.hpp"
#include "test_support.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/code/uri.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/sdl3.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

using wb::code::CodeEditor;
using wb::code::CodeOptions;
using wb::code::LspClient;
using wb::code::LspServerConfig;
using wb::code::LspState;
using wb::code::test::pumpUntil;

namespace {

// The standard servers per language, in the order of Decisions "Server presets" (C#: csharp-ls
// first). Task 8 adds them to the library as serversForLanguage (lsp_servers.hpp); until then
// this list mirrors those presets.
std::vector<LspServerConfig> presets(std::string_view languageId, const std::string& rootPath) {
    const auto preset = [&](std::string name, std::vector<std::string> command, std::vector<std::string> ids) {
        LspServerConfig c;
        c.name = std::move(name);
        c.command = std::move(command);
        c.languageIds = std::move(ids);
        c.rootPath = rootPath;
        return c;
    };
    std::vector<LspServerConfig> out;
    if (languageId == "c" || languageId == "cpp") {
        out.push_back(preset("clangd", {"clangd"}, {"c", "cpp"}));
    } else if (languageId == "python") {
        LspServerConfig c = preset("pyright", {"pyright-langserver", "--stdio"}, {"python"});
        wb::code::Json analysis = wb::code::Json::object();
        analysis.set("autoSearchPaths", true);
        wb::code::Json python = wb::code::Json::object();
        python.set("analysis", std::move(analysis));
        c.settings = wb::code::Json::object();
        c.settings.set("python", std::move(python));
        out.push_back(std::move(c));
    } else if (languageId == "lua") {
        out.push_back(preset("lua-language-server", {"lua-language-server"}, {"lua"}));
    } else if (languageId == "csharp") {
        out.push_back(preset("csharp-ls", {"csharp-ls"}, {"csharp"}));
        out.push_back(preset("OmniSharp", {"OmniSharp", "-lsp"}, {"csharp"}));
    }
    return out;
}

struct Sample {
    std::string_view languageId;
    std::string_view file;
    std::string_view text;
    wb::TextPosition caret;  // where completion is asked (after a member access)
};

constexpr Sample kSamples[] = {
    {"cpp", "main.cpp", "struct S { int alpha; int beta; };\nint main() {\n  S s;\n  s.\n}\n", {3, 4}},
    {"python", "main.py", "import os\nos.\n", {1, 3}},
    {"lua", "main.lua", "local t = { alpha = 1, beta = 2 }\nprint(t.)\n", {1, 8}},
    {"csharp", "Program.cs", "class P { static void Main() { var s = \"x\"; s. } }\n", {0, 46}},
};

}  // namespace

TEST_CASE("real servers answer when installed") {
    const char* optIn = SDL_getenv("WB_TEST_REAL_LSP");
    if (!optIn || std::string_view(optIn) != "1") {
        MESSAGE("real language servers skipped: set WB_TEST_REAL_LSP=1 to run them");
        return;
    }
    const std::string root = wb::test::scratchDir();
    wb::sdl3::ProcessLauncher launcher;
    for (const Sample& sample : kSamples) {
        const std::string path = wb::test::scratchPath(sample.file);
        {
            std::ofstream f(path, std::ios::binary);
            f << sample.text;
        }
        for (LspServerConfig& cfg : presets(sample.languageId, root)) {
            const std::string name = cfg.name;
            CAPTURE(name);
            wb::test::FakePlatform platform;
            wb::Context ctx;
            wb::Window& win = ctx.createWindow({.size = {600, 400}});
            wb::TextEdit& te = win.root().add<wb::Column>().add<wb::TextEdit>();
            ctx.setPlatform(&platform);
            te.setText(sample.text);
            te.layout().stretch = 1;
            ctx.update(0);
            auto editor = std::make_unique<CodeEditor>(
                te, CodeOptions{.uri = wb::code::pathToUri(path), .languageId = std::string(sample.languageId)});
            auto client = LspClient::start(ctx, launcher, std::move(cfg));
            editor->addService(client);
            REQUIRE(pumpUntil(ctx, [&] {
                return client->state() == LspState::Running || client->state() == LspState::Failed;
            }, 60));
            if (client->state() == LspState::Failed) {
                if (client->failure().find("could not start") != std::string::npos) {
                    MESSAGE(name << " is not installed: " << client->failure());
                    editor.reset();
                    client.reset();
                    continue;
                }
                FAIL(name << " failed: " << client->failure());
            }
            te.focus();
            te.setSelection({sample.caret, sample.caret});
            ctx.update(0);
            REQUIRE(editor->triggerCompletion());
            // Real servers may index first: a generous hang guard, never a timing bound.
            CHECK(pumpUntil(ctx, [&] { return !editor->completionLabels().empty(); }, 90));
            MESSAGE(name << " answered " << editor->completionLabels().size() << " completion items");
            client->shutdown();
            CHECK(pumpUntil(ctx, [&] { return client->state() == LspState::Stopped; }, 30));
            editor.reset();
            client.reset();
        }
    }
}
