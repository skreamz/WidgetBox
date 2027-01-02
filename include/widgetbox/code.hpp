#pragma once
/// @file
/// widgetbox::code: the optional code module for TextEdit (link widgetbox::code). It uses TextEdit's
/// public hooks, and one private one for the phone keyboard's defaults (CodeEditor); widgetbox.hpp
/// does not include it, and the toolkit is complete without it.

#include "widgetbox/code/code_editor.hpp"
#include "widgetbox/code/code_font.hpp"
#include "widgetbox/code/editing.hpp"
#include "widgetbox/code/highlighter.hpp"
#include "widgetbox/code/json.hpp"
#include "widgetbox/code/language_service.hpp"
#include "widgetbox/code/lexer.hpp"
#include "widgetbox/code/snippet.hpp"
#include "widgetbox/code/uri.hpp"
#if defined(WB_CODE_HAS_LSP) && WB_CODE_HAS_LSP
#include "widgetbox/code/lsp_client.hpp"
#include "widgetbox/code/lsp_servers.hpp"
#endif
