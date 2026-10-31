// The standard language server presets (Decisions "Server presets").
#include "widgetbox/code/lsp_servers.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/code/json.hpp"

namespace wb::code {

namespace {

LspServerConfig preset(std::string name, std::vector<std::string> command, std::vector<std::string> languageIds,
                       std::string rootPath) {
    LspServerConfig c;
    c.name = std::move(name);
    c.command = std::move(command);
    c.languageIds = std::move(languageIds);
    c.rootPath = std::move(rootPath);
    return c;
}

}  // namespace

LspServerConfig clangdServer(std::string rootPath) {
    return preset("clangd", {"clangd"}, {"c", "cpp"}, std::move(rootPath));
}

LspServerConfig pyrightServer(std::string rootPath) {
    LspServerConfig c =
        preset("pyright", {"pyright-langserver", "--stdio"}, {"python"}, std::move(rootPath));
    Json analysis = Json::object();
    analysis.set("autoSearchPaths", true);
    Json python = Json::object();
    python.set("analysis", std::move(analysis));
    c.settings = Json::object();
    c.settings.set("python", std::move(python));
    return c;
}

LspServerConfig luaLanguageServer(std::string rootPath) {
    return preset("lua-language-server", {"lua-language-server"}, {"lua"}, std::move(rootPath));
}

LspServerConfig csharpLsServer(std::string rootPath) {
    return preset("csharp-ls", {"csharp-ls"}, {"csharp"}, std::move(rootPath));
}

LspServerConfig omniSharpServer(std::string rootPath) {
    return preset("OmniSharp", {"OmniSharp", "-lsp"}, {"csharp"}, std::move(rootPath));
}

std::vector<LspServerConfig> serversForLanguage(std::string_view languageId, std::string rootPath) {
    std::vector<LspServerConfig> out;
    if (languageId == "c" || languageId == "cpp") {
        out.push_back(clangdServer(std::move(rootPath)));
    } else if (languageId == "python") {
        out.push_back(pyrightServer(std::move(rootPath)));
    } else if (languageId == "lua") {
        out.push_back(luaLanguageServer(std::move(rootPath)));
    } else if (languageId == "csharp") {
        out.push_back(csharpLsServer(rootPath));
        out.push_back(omniSharpServer(std::move(rootPath)));
    }
    return out;
}

}  // namespace wb::code
