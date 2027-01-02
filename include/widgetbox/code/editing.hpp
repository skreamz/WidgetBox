#pragma once
/// @file
/// widgetbox::code editing plug-ins: auto-indent, bracket and quote pairing, and the line commands
/// (move, duplicate, comment toggles), as TextEditPlugins built on TextEdit's public hooks.
///
/// Common rules:
/// - Each plug-in takes the Lexer whose config() and indent rules it follows (null: the plug-in
///   does nothing) and an optional Highlighter on the same TextEdit and lexer, through which it
///   knows strings and comments and the state a line is entered with. Without one (or while a
///   line is not lexed yet) auto-indent lexes from state 0 with a context of its own, and pairing
///   applies everywhere.
/// - One TextEdit per plug-in. A plug-in drops its Highlighter pointer on TextEdit::destroyed;
///   while the TextEdit is alive the Highlighter must outlive the plug-in's use (CodeEditor
///   destroys its plug-ins' Highlighter only after removing them).
/// - Every command applies at every selection as one undo step that restores the selections it
///   began with, and does nothing in read-only mode (its key then bubbles). Keys never reach a
///   plug-in while an IME composition is in progress, and text of more than one character (an IME
///   commit, a paste through typeText) is never paired or dedented: it is typed as given.
/// - Default priorities (CodeEditor's): pairing 50, auto-indent 40, line commands 30.

#include <memory>

#include "widgetbox/code/highlighter.hpp"
#include "widgetbox/code/lexer.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_edit_hooks.hpp"

namespace wb::code {

/// @addtogroup editor
/// @{

/// Enter (plain or with Shift) at every selection inserts "\n" plus the line's leading whitespace
/// (up to the caret), one indent unit more when the lexer's indentChange of the text before the
/// caret is > 0 and one less (not below none) when it is < 0; one undo step. Between a bracket
/// pair of config().brackets ("{|}", not inside a string or comment) it puts the closer on its
/// own line at the line's indent, the caret on an indented line between. A line that holds only
/// whitespace keeps none when Enter leaves it, and the whitespace Enter inserts on a line that
/// stays blank is removed once no caret is on it (with the event's edit). The indent unit is the
/// TextEdit's (`'\t'`, or indentWidth() spaces after setIndentUsingSpaces); an indent holding the
/// other kind of blank is rebuilt in the unit's style when a unit is added, so they never mix;
/// removing one unit removes a trailing tab, or up to indentWidth() trailing spaces. While
/// TextEdit::enterSubmits(), plain Enter is the TextEdit's (it submits), and Shift+Enter does this.
///
/// Electric dedent, once per line, never inside a string or comment (by the Highlighter's state,
/// or the lexer from state 0 without one), and only for a line deeper than where it belongs: at
/// the previous non-blank line's indent when that line opens a block (indentChange > 0, or it
/// starts with one of config().compoundKeywords), else one unit left of it. A typed closing
/// bracket (dedentsLine of it) on a line with only whitespace before the caret removes one unit
/// at once; a keyword (dedentsLine of the one word between the indent and the caret: Lua
/// end/else/elseif/until, Python else/elif/except/finally) removes one when the character typed
/// right after it is not an identifier byte, or Enter is pressed right after it (P21), so
/// `elsewhere`, `endpoint` and `end -- x` dedent at most once.
class AutoIndentPlugin final : public TextEditPlugin {
public:
    explicit AutoIndentPlugin(std::shared_ptr<const Lexer> lexer, Highlighter* highlighter = nullptr);
    ~AutoIndentPlugin() override;
    AutoIndentPlugin(const AutoIndentPlugin&) = delete;
    AutoIndentPlugin& operator=(const AutoIndentPlugin&) = delete;

    void attached(TextEdit& te) override;
    void detached(TextEdit& te) override;
    bool keyDown(TextEdit& te, const KeyEvent& k) override;
    bool textInput(TextEdit& te, std::string_view text) override;
    void selectionChanged(TextEdit& te) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Bracket and quote pairing. Typing one opener of config().brackets or quote of config().quotes,
/// with every selection empty, inserts the pair at every caret with the carets between (with the
/// typing, one undo step: EditMerge::Typing), when every caret allows it: not inside a string or
/// comment (known through the Highlighter), the next character is not an identifier byte, and for
/// a quote the previous character is neither the same quote nor an identifier byte (unless the
/// identifier before the caret is one of config().stringPrefixes: Python's f"", C++'s u8"").
/// The next character must be a blank, the line's end or one of ;:.,=}])> (as VS Code's
/// autoCloseBefore), so `(` before a word, a digit or a quote is typed alone.
/// With config().tripleQuotes, a quote typed after two of it (not three) inserts three more
/// (`"""|"""`). With every selection non-empty, an opener or quote wraps each selection, which
/// stays selected. Typing a closer this plug-in inserted (by pairing or wrapping), right after
/// every caret, types over it (one undo step with the typing; a triple closer one quote at a
/// time). Backspace with every caret right between a pair this plug-in inserted (nothing left
/// between them) deletes both. The plug-in forgets an inserted closer when no caret is left on
/// its line, its document is replaced or reset, or the text changes at the pair otherwise than
/// between its opener and closer on that line.
class PairingPlugin final : public TextEditPlugin {
public:
    explicit PairingPlugin(std::shared_ptr<const Lexer> lexer, Highlighter* highlighter = nullptr);
    ~PairingPlugin() override;
    PairingPlugin(const PairingPlugin&) = delete;
    PairingPlugin& operator=(const PairingPlugin&) = delete;

    void attached(TextEdit& te) override;
    void detached(TextEdit& te) override;
    bool keyDown(TextEdit& te, const KeyEvent& k) override;
    bool textInput(TextEdit& te, std::string_view text) override;
    void selectionChanged(TextEdit& te) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// The line commands' keys (Primary is Modifiers::primary, without Alt): Alt+Up/Alt+Down moveLines,
/// Primary+Shift+D duplicateLines, Primary+/ toggleLineComment and Primary+Shift+/
/// toggleBlockComment with the lexer's config(). Alt+Up/Down are consumed even at the document's
/// edge (where they do nothing); Shift+Alt+Up/Down stay TextEdit's add-caret keys. In read-only
/// mode every key bubbles.
class LineCommandsPlugin final : public TextEditPlugin {
public:
    explicit LineCommandsPlugin(std::shared_ptr<const Lexer> lexer, Highlighter* highlighter = nullptr);
    ~LineCommandsPlugin() override;
    LineCommandsPlugin(const LineCommandsPlugin&) = delete;
    LineCommandsPlugin& operator=(const LineCommandsPlugin&) = delete;

    bool keyDown(TextEdit& te, const KeyEvent& k) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// The line commands, public for menus and hosts. Each is one undo step (EditMerge::Never) that
/// restores the selections it began with, and returns whether it edited (false in read-only mode
/// and when there is nothing to do). The lines a selection touches are its lines, without the
/// last one when it ends at that line's start (as Tab's indent).
///
/// Moves the touched lines up (direction < 0) or down (> 0) past the line next to them; blocks of
/// adjacent touched lines move together, and the selections move with their text. A folded region
/// is one unit: a block starting it takes it whole, and a block steps over a folded neighbour;
/// fold regions inside a moved block or unit move with it (still folded), and one crossing a
/// moved range's edge is dropped. Nothing when a block is at the document's edge (or direction
/// is 0).
bool moveLines(TextEdit& te, int direction);
/// Copies each block of touched lines (with a folded region it starts, whole) below itself; the
/// selections go to the copies, and fold regions inside a block are copied with it.
bool duplicateLines(TextEdit& te);
/// Uncomments the touched lines when every non-blank one starts, after its indent, with
/// config.lineComment (removing it and one space after it), not counting a line that starts with
/// a blockCommentStart beginning with it (Lua's --[[); otherwise comments every non-blank touched
/// line with lineComment and a space, at the smallest indent of those lines in display columns
/// (tabs at tabWidth()). A selection grows at its start over a marker inserted there. False
/// without a line comment or a non-blank touched line.
bool toggleLineComment(TextEdit& te, const LanguageConfig& config);
/// Toggles a block comment (config.blockCommentStart/End) around each non-empty selection, or the
/// text of the caret's line after its indent: removes the delimiters (and one space inside each)
/// when the selection's text starts and ends with them or they surround it, else wraps it as
/// `/* text */` (the selection keeps its text).
/// Every selection is unwrapped when every one is wrapped, else every one not wrapped is wrapped.
/// False without a block comment.
bool toggleBlockComment(TextEdit& te, const LanguageConfig& config);

/// @}

}  // namespace wb::code
