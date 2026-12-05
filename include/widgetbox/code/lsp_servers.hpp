#pragma once
/// @file
/// widgetbox::code: configurations for the standard language servers (clangd, Pyright,
/// lua-language-server, csharp-ls and OmniSharp), to pass to LspClient::start.
///
/// A preset sets the name, the command, the language ids and (Pyright) the settings only. The
/// user installs the server; the host finds out whether it is available by starting it: a missing
/// program makes the client Failed ("could not start '<program>': ..."), and the host may then try
/// the next config serversForLanguage returned. `rootPath` is the workspace root (an absolute
/// path, or empty), also the server's working directory.
///
/// Desktop only: with WIDGETBOX_CODE_LSP off (forced on Android and iOS) this header is an error.

#if !defined(WB_CODE_HAS_LSP) || !WB_CODE_HAS_LSP
#error "widgetbox/code/lsp_servers.hpp needs the LSP client: configure with -DWIDGETBOX_CODE_LSP=ON (desktop only)"
#endif

#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/code/lsp_client.hpp"

namespace wb::code {

/// @addtogroup editor
/// @{

/// clangd: {"clangd"}, for "c" and "cpp".
LspServerConfig clangdServer(std::string rootPath);
/// Pyright: {"pyright-langserver", "--stdio"}, for "python", with the settings
/// {"python": {"analysis": {"autoSearchPaths": true}}}.
LspServerConfig pyrightServer(std::string rootPath);
/// lua-language-server: {"lua-language-server"}, for "lua".
LspServerConfig luaLanguageServer(std::string rootPath);
/// csharp-ls: {"csharp-ls"}, for "csharp".
LspServerConfig csharpLsServer(std::string rootPath);
/// OmniSharp: {"OmniSharp", "-lsp"}, for "csharp".
LspServerConfig omniSharpServer(std::string rootPath);

/// The presets serving `languageId`, in the order to try them ("csharp": csharp-ls, then
/// OmniSharp); empty for a language without one.
std::vector<LspServerConfig> serversForLanguage(std::string_view languageId, std::string rootPath);

/// @}

}  // namespace wb::code
