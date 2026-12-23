// Code IDE: a compact code editor built from WidgetBox's editor widgets and widgetbox::code, on a
// small invented game project ("Starfall") whose files are bundled with the example
// (samples.cpp: C++, Lua, Python, C#, CMake and Markdown, compiled in; nothing is read from disk).
//
// - A DockSpace holds every panel: the Explorer (a TreeView of the project, expanded to the open
//   files) on the left, the open files in the centre (one closable DockPanel per file, so the
//   centre stack is the tab view of open files: drag a tab to split the editor or float it), and
//   the Console and Problems tabbed below them. View > Reset Layout restores the layout saved
//   (DockSpace::saveLayout) when the window was built; View also reopens closed panels.
// - Each file is a TextEdit made a code editor by wb::code::CodeEditor: syntax colours from the
//   lexer for its extension, the bundled JetBrains Mono, line numbers, folding by indentation,
//   auto-indent, bracket pairing, line commands and the diagnostics gutter. A "breakpoints"
//   gutter column of the example's own sits left of them: a click (or F9 at the caret's line)
//   toggles a red marker, themed through the GutterMarker.breakpoint rule. Primary+F opens the
//   find bar (Edit > Find too), Primary+H with the replace row.
// - A host language service (StarfallService, starfall_service.cpp) knows the project's World
//   API in all four languages: typing "world_." (C++), "world:" (Lua), "world." (Python) or
//   "_world." (C#) lists its members as snippets, Primary+Space offers keywords and the
//   project's types, the pointer resting on a member shows its signature, and a call of a member
//   that does not exist gets a squiggle and a gutter marker (an Error in C++ and C#, a Warning in
//   Lua and Python). Every open file's diagnostics are listed in Problems (a TableView); activate
//   a row to jump to it. F8 steps through a file's diagnostics.
// - The Console is a read-only TextEdit holding a fake build log coloured through a span layer;
//   Build > Build (F7) streams a new one, made from the C++ files' current diagnostics, so fixing
//   "findEntity" in game.cpp makes the next build succeed. Run and Debug post a toast.
// - A menu bar and a toolbar of the same commands (and a build configuration Dropdown), and a
//   status bar with the problem count, the caret's line and column, the indentation, the
//   encoding and the active file's language. View switches between a dark and a light variant of
//   the example's own violet theme (built from themes::editorDarkTokens/editorLightTokens).
// - Opening state: game.cpp active, scrolled so its error line sits mid-view with the caret on it
//   (squiggle, gutter marker, "Ln 33" in the status bar) and a breakpoint a few lines above,
//   enemy_ai.lua in the tab behind it (with a warning), the Explorer expanded to both with
//   game.cpp selected, the Console showing the failed build and Problems listing both diagnostics.
//
// Substitutions: the design mentions a command palette "if the library's popups make it cheap";
// it is left out (the menus, the toolbar and the shortcuts cover the commands), as is an
// outline panel (Problems fills the bottom dock instead). No --vulkan path: the example runs
// through wb::App only.
//
// Flags (the smoke tests run them under the offscreen video driver):
//   --open <file>   also open that project file ("pack_assets.py" or "tools/pack_assets.py") and
//                   make it the active tab;
//   --completion    after the first frame, bring game.cpp to the front, put the caret after
//                   "world_." and open the completion list there;
//   --find          after the first frame, bring game.cpp to the front and open its find bar
//                   searching for "world_" (not with --completion: each takes the focus);
//   (Every run opens game.cpp with its error line centred in the view, caret on it.)
//   --frames <n>    with --exit, quit after n frames (default 120);
//   --exit          quit after the frames, then check the run: the open tabs, the active file's
//                   language, game.cpp's error diagnostic listed in Problems and in view (the
//                   caret on its line), its breakpoint in view, a populated Console, the
//                   Explorer expanded to the open files and selecting the active one, and the
//                   completion list or find bar when their flag was given. A failed check prints
//                   "code-ide-check-failed: <why>" and exits with 1.
// An unknown flag, or --open naming no text file of the project, prints the usage and exits with 2.
#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL_log.h>

#include <widgetbox/app.hpp>
#include <widgetbox/code.hpp>
#include <widgetbox/command.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/dock.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/signal.hpp>
#include <widgetbox/table_view.hpp>
#include <widgetbox/text_document.hpp>
#include <widgetbox/text_edit.hpp>
#include <widgetbox/theme.hpp>
#include <widgetbox/toast.hpp>
#include <widgetbox/toolbar.hpp>
#include <widgetbox/tree_view.hpp>
#include <widgetbox/widgets.hpp>

#include "samples.hpp"
#include "starfall_service.hpp"

namespace {

using code_ide::Sample;

constexpr wb::Size kWindowSize{1280, 800};
// The smallest window the panels are usable in: the Explorer, an editor of 80 columns and the
// Console under it.
constexpr wb::Size kMinSize{960, 600};
constexpr std::string_view kUsage =
    "usage: widgetbox_code_ide [--open <file>] [--completion] [--find] [--frames <n>] [--exit]";
// The file the IDE opens on, the one behind it, and where its breakpoint starts.
constexpr std::string_view kMainFile = "src/game.cpp";
constexpr std::string_view kSecondFile = "scripts/enemy_ai.lua";
constexpr std::string_view kBreakpointText = "spawnWave(++wave_);";
// --completion's spot: right after "world_." on this line of game.cpp; --find's query.
constexpr std::string_view kCompletionText = "world_.tick(dt);";
constexpr std::string_view kFindQuery = "world_";
// Seconds between the lines a build streams into the Console.
constexpr double kBuildLineSeconds = 0.06;
// A tab's title marks unsaved edits with a bullet (U+2022).
constexpr std::string_view kModifiedMark = " \xE2\x80\xA2";

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Options {
    std::string open;
    bool completion = false, find = false, exitAfter = false;
    std::uint64_t frames = 120;
};

Options parseOptions(int argc, char* argv[]) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--completion") {
            o.completion = true;
        } else if (arg == "--find") {
            o.find = true;
        } else if (arg == "--exit") {
            o.exitAfter = true;
        } else if (arg == "--open" && i + 1 < argc) {
            o.open = argv[++i];
            const Sample* s = code_ide::findSample(o.open);
            if (!s || s->source.empty()) {
                std::string names;
                for (const Sample& f : code_ide::samples())
                    if (!f.source.empty()) names += "\n  " + std::string(f.path);
                throw UsageError("--open: no text file '" + o.open + "' in the project; its files:" + names);
            }
        } else if (arg == "--frames" && i + 1 < argc) {
            const std::string_view n = argv[++i];
            std::uint64_t v = 0;
            const auto [end, ec] = std::from_chars(n.data(), n.data() + n.size(), v);
            if (ec != std::errc{} || end != n.data() + n.size() || v == 0)
                throw UsageError("--frames takes a positive whole number");
            o.frames = v;
        } else {
            throw UsageError("unknown argument '" + std::string(arg) + "'");
        }
    }
    // Each puts the focus somewhere else (the editor, the find field), and the list closes on blur.
    if (o.completion && o.find) throw UsageError("--completion and --find are separate states: give one");
    return o;
}

// The example's theme: the editor density with a violet accent and deeper blue-grey surfaces,
// plus its own rules (the breakpoint marker, the status bar, italic comments).
std::shared_ptr<const wb::Theme> makeTheme(bool light) {
    wb::ThemeTokens k = light ? wb::themes::editorLightTokens() : wb::themes::editorDarkTokens();
    if (light) {
        k.palette.primary = wb::Color::fromHex(0x6A55D8FF);
        k.palette.focusRing = wb::Color::fromHex(0x8C7BEAFF);
    } else {
        k.palette.background = wb::Color::fromHex(0x13151CFF);
        k.palette.surface = wb::Color::fromHex(0x191C25FF);
        k.palette.surfaceRaised = wb::Color::fromHex(0x232735FF);
        k.palette.border = wb::Color::fromHex(0x2B3040FF);
        k.palette.primary = wb::Color::fromHex(0x8B7CF6FF);
        k.palette.focusRing = wb::Color::fromHex(0xA99CFFFF);
    }
    const std::shared_ptr<wb::Theme> t = wb::themes::fromTokens(k);
    t->rule({"GutterMarker", "breakpoint"}, {.foreground = wb::Color::fromHex(0xE5484DFF)});
    t->rule({"Panel", "status-bar"}, {.background = k.palette.primary,
                                      .borderWidth = 0.0f,
                                      .radius = 0.0f,
                                      .padding = wb::Insets{10, 3, 10, 3}});
    t->rule({"Label", "status"}, {.foreground = k.palette.onPrimary});
    // Comments in italic (a synthesised slant keeps the monospace advances, so columns still line
    // up; a synthesised bold would widen them, so keywords stay regular).
    t->rule({"TextSpan", "comment"}, {.fontItalic = true});
    return t;
}

std::string languageName(const Sample& s, const wb::code::Lexer* lexer) {
    if (lexer) {
        const std::string_view id = lexer->name();
        if (id == "cpp") return "C++";
        if (id == "lua") return "Lua";
        if (id == "python") return "Python";
        if (id == "csharp") return "C#";
        return std::string(id);
    }
    if (s.path.ends_with(".md")) return "Markdown";
    if (code_ide::fileName(s.path) == "CMakeLists.txt") return "CMake";
    return "Plain Text";
}

// The position just after `marker`'s first occurrence (or at `offset` bytes into it).
std::optional<wb::TextPosition> findText(const wb::TextDocument& doc, std::string_view marker, std::size_t offset) {
    std::string line;
    for (std::size_t n = 0; n < doc.lineCount(); ++n) {
        doc.lineText(n, line);
        if (const std::size_t at = line.find(marker); at != std::string::npos) return wb::TextPosition{n, at + offset};
    }
    return std::nullopt;
}

// Problems' rows: every open file's diagnostics (severity, message, file, line:column).
class ProblemsModel final : public wb::ListModel {
public:
    struct Row {
        wb::code::Severity severity;
        std::string message, file;
        wb::TextPosition at;
        std::string path;  // the project path, to open the file
    };
    std::size_t rowCount() const override { return rows_.size(); }
    std::string text(std::size_t row, std::size_t column) const override {
        if (row >= rows_.size()) return {};
        const Row& r = rows_[row];
        switch (column) {
        case 0: return r.severity == wb::code::Severity::Error     ? "Error"
                       : r.severity == wb::code::Severity::Warning ? "Warning"
                                                                    : "Info";
        case 1: return r.message;
        case 2: return r.file;
        case 3: return std::to_string(r.at.line + 1) + ":" + std::to_string(r.at.column + 1);
        default: return {};
        }
    }
    void setRows(std::vector<Row> rows) {
        rows_ = std::move(rows);
        reset.emit();
    }
    const std::vector<Row>& rows() const { return rows_; }

private:
    std::vector<Row> rows_;
};

// The whole IDE window. Built after the App and destroyed before it, so the CodeEditors go while
// their TextEdits are alive; the signal connections to `this` are dropped first.
class CodeIde {
public:
    CodeIde(wb::App& app, const Options& o);
    ~CodeIde();
    CodeIde(const CodeIde&) = delete;
    CodeIde& operator=(const CodeIde&) = delete;

    // After the first frame (the editors laid out): --completion and --find.
    void afterFirstFrame();
    // The --exit checks: empty when the run is right, else why not.
    std::string check() const;

private:
    struct OpenFile {
        const Sample* sample = nullptr;
        std::string language;
        wb::DockPanel* panel = nullptr;
        wb::TextEdit* edit = nullptr;
        std::unique_ptr<wb::code::CodeEditor> code;
        bool modified = false;
    };

    void buildCommands();
    void buildMenus(wb::Widget& page);
    void buildToolbar(wb::Widget& page);
    void buildExplorer();
    void buildBottomPanels(wb::DockPanel& anchor);
    void buildStatusBar(wb::Widget& page);

    OpenFile* fileOf(const wb::DockPanel* panel);
    const OpenFile* fileFor(std::string_view path) const;
    // Opens the file (or shows its panel again) and makes it the active tab.
    OpenFile* openFile(const Sample& s);
    // Expands the Explorer's folders down to a file.
    void expandTo(std::string_view path);
    void toggleBreakpoint(OpenFile& f, std::size_t line);
    void setCurrent(OpenFile* f);
    void refreshStatus();
    void refreshProblems();
    void jumpTo(const ProblemsModel::Row& r);
    // The build log from the C++ files' diagnostics; streamed (Build) or written at once.
    std::vector<std::string> buildLog() const;
    void writeLog(const std::vector<std::string>& lines, bool stream);
    void appendLogLine(const std::string& text);
    void notify(std::string text, wb::ToastKind kind);

    wb::App& app_;
    wb::Context& ctx_;
    wb::Window& win_;
    const Options opts_;
    std::shared_ptr<const wb::Theme> dark_ = makeTheme(false), light_ = makeTheme(true);

    std::map<std::string, wb::Command*, std::less<>> cmds_;
    wb::DockSpace* space_ = nullptr;
    std::string defaultLayout_;
    wb::DockPanel *explorer_ = nullptr, *console_ = nullptr, *problems_ = nullptr;
    // Explorer.
    std::shared_ptr<wb::TreeStore> store_ = std::make_shared<wb::TreeStore>();
    wb::TreeView* tree_ = nullptr;
    std::map<wb::ItemKey, const Sample*> sampleOf_;
    std::map<std::string, wb::ItemKey, std::less<>> itemOf_;  // by path, folders included
    // Console and Problems.
    wb::TextEdit* log_ = nullptr;
    wb::SpanLayerId logSpans_{};
    std::uint16_t logError_ = 0, logWarning_ = 0, logOk_ = 0, logDim_ = 0, logCommand_ = 0;
    std::vector<std::string> pendingLog_;
    std::size_t pendingAt_ = 0;
    wb::TimerId buildTimer_ = wb::TimerId::Invalid;
    std::shared_ptr<ProblemsModel> problemsModel_ = std::make_shared<ProblemsModel>();
    wb::TableView* problemsTable_ = nullptr;
    // Status bar.
    wb::Label *problemsLabel_ = nullptr, *cursorLabel_ = nullptr, *indentLabel_ = nullptr,
              *languageLabel_ = nullptr;
    // The open files, in opening order; the one the status bar describes.
    std::vector<std::unique_ptr<OpenFile>> files_;
    OpenFile* current_ = nullptr;
    // Connections to `this`, dropped first in the destructor.
    std::vector<wb::ScopedConnection> conns_;
};

CodeIde::CodeIde(wb::App& app, const Options& o)
    : app_(app), ctx_(app.context()), win_(app.window()), opts_(o) {
    ctx_.setTheme(dark_);
    buildCommands();

    // The page: menu bar, toolbar, the dock space, the status bar.
    auto& page = win_.root().add<wb::Column>();
    buildMenus(page);
    buildToolbar(page);
    space_ = &page.add<wb::DockSpace>();
    space_->layout().stretch = 1;
    buildStatusBar(page);

    // The first file goes into the main area; the bottom dock goes under it, the Explorer along
    // the whole left edge.
    const Sample* mainSample = code_ide::findSample(kMainFile);
    OpenFile* mainFile = openFile(*mainSample);
    // The opening view: the caret at the start of the first diagnostic's line, in the middle of
    // the editor once it has a size.
    if (const std::vector<wb::code::Diagnostic> diagnostics = mainFile->code->diagnostics(); !diagnostics.empty()) {
        const wb::TextPosition at = diagnostics.front().range.start;
        mainFile->edit->setSelection({at, at});
        mainFile->edit->revealPosition(at, wb::RevealAlign::Center);
    }
    buildBottomPanels(*mainFile->panel);
    buildExplorer();  // after game.cpp: expands the tree to it
    openFile(*code_ide::findSample(kSecondFile));
    if (const auto at = findText(mainFile->edit->document(), kBreakpointText, 0)) toggleBreakpoint(*mainFile, at->line);

    conns_.emplace_back(space_->activePanelChanged.connect([this](wb::DockPanel* p) {
        if (OpenFile* f = fileOf(p)) setCurrent(f);
    }));
    writeLog(buildLog(), false);
    console_->activate();
    mainFile->panel->activate();
    setCurrent(mainFile);
    if (!opts_.open.empty()) openFile(*code_ide::findSample(opts_.open));
    defaultLayout_ = space_->saveLayout();
}

CodeIde::~CodeIde() {
    conns_.clear();
    ctx_.cancelTimer(buildTimer_);
    current_ = nullptr;
    files_.clear();  // the CodeEditors, while their TextEdits are alive
}

void CodeIde::buildCommands() {
    wb::CommandRegistry& reg = ctx_.commands();
    auto key = [](const char* text) { return wb::Shortcut::parse(text); };
    auto add = [&](const char* id, const char* label, std::optional<wb::Shortcut> shortcut,
                   std::function<void()> fn) -> wb::Command& {
        wb::Command& c = reg.add(id, label, shortcut);
        conns_.emplace_back(c.triggered.connect(std::move(fn)));
        cmds_[id] = &c;
        return c;
    };
    add("file.new", "&New File", key("Primary+N"), [this] { notify("New files are not part of the example", wb::ToastKind::Info); });
    add("file.open", "&Open...", key("Primary+O"), [this] {
        if (explorer_) explorer_->activate();
    });
    add("file.save", "&Save", key("Primary+S"), [this] {
        if (!current_) return;
        current_->modified = false;
        current_->panel->setTitle(std::string(code_ide::fileName(current_->sample->path)));
        notify("Saved " + std::string(current_->sample->path) + " (in memory)", wb::ToastKind::Success);
    });
    add("file.close", "&Close Tab", key("Primary+W"), [this] {
        if (current_) space_->closePanel(*current_->panel);
    });
    add("file.quit", "&Quit", key("Primary+Q"), [this] { app_.quit(0); });
    add("edit.undo", "&Undo", key("Primary+Z"), [this] {
        if (current_) current_->edit->undo();
    });
    add("edit.redo", "&Redo", key("Primary+Shift+Z"), [this] {
        if (current_) current_->edit->redo();
    });
    // Primary+F and Primary+H are the TextEdit's own keys; the menu items reach the same bar.
    add("edit.find", "&Find", std::nullopt, [this] {
        if (current_) current_->edit->openFind(false);
    });
    add("edit.replace", "&Replace", std::nullopt, [this] {
        if (current_) current_->edit->openFind(true);
    });
    add("edit.next-problem", "Next &Problem", std::nullopt, [this] {
        if (current_) current_->code->nextDiagnostic(true);
    });
    add("build.build", "&Build", key("F7"), [this] { writeLog(buildLog(), true); });
    add("build.run", "&Run", key("Primary+F5"), [this] { notify("Running starfall (Debug)", wb::ToastKind::Info); });
    add("build.debug", "Start &Debugging", key("F5"), [this] {
        notify("Debugging starfall: stopped at a breakpoint in game.cpp", wb::ToastKind::Warning);
    });
    add("build.breakpoint", "Toggle Brea&kpoint", key("F9"), [this] {
        if (current_) toggleBreakpoint(*current_, current_->edit->caret().line);
    });
    add("view.explorer", "&Explorer", std::nullopt, [this] { space_->showPanel(*explorer_); });
    add("view.console", "&Console", std::nullopt, [this] { space_->showPanel(*console_); });
    add("view.problems", "&Problems", std::nullopt, [this] { space_->showPanel(*problems_); });
    add("view.reset", "&Reset Layout", std::nullopt, [this] { space_->restoreLayout(defaultLayout_); });
    wb::Command& darkCmd = add("view.theme.dark", "&Dark Theme", std::nullopt, [this] { ctx_.setTheme(dark_); });
    wb::Command& lightCmd = add("view.theme.light", "&Light Theme", std::nullopt, [this] { ctx_.setTheme(light_); });
    darkCmd.setGroup("theme");
    lightCmd.setGroup("theme");
    darkCmd.setChecked(true);
    add("help.about", "&About", std::nullopt, [this] {
        notify("Code IDE: a WidgetBox example built on widgetbox::code", wb::ToastKind::Info);
    });
}

void CodeIde::buildMenus(wb::Widget& page) {
    auto& bar = page.add<wb::MenuBar>();
    auto items = [this](wb::Menu& menu, std::initializer_list<const char*> ids) {
        for (const char* id : ids) {
            if (std::string_view(id) == "-")
                menu.addSeparator();
            else
                menu.addCommand(*cmds_.at(id));
        }
    };
    items(bar.addMenu("&File"), {"file.new", "file.open", "file.save", "-", "file.close", "-", "file.quit"});
    items(bar.addMenu("&Edit"), {"edit.undo", "edit.redo", "-", "edit.find", "edit.replace", "-", "edit.next-problem"});
    items(bar.addMenu("&View"), {"view.explorer", "view.console", "view.problems", "-", "view.reset", "-",
                                 "view.theme.dark", "view.theme.light"});
    items(bar.addMenu("&Build"), {"build.build", "build.run", "build.debug", "-", "build.breakpoint"});
    items(bar.addMenu("&Help"), {"help.about"});
}

void CodeIde::buildToolbar(wb::Widget& page) {
    auto& toolbar = page.add<wb::Toolbar>();
    toolbar.setAccessibleName("Main toolbar");
    for (const char* id : {"file.new", "file.open", "file.save", "-", "edit.undo", "edit.redo", "-", "build.build",
                           "build.run", "build.debug", "-", "edit.find"}) {
        if (std::string_view(id) == "-")
            toolbar.addSeparator();
        else
            toolbar.addCommand(*cmds_.at(id));
    }
    auto& config = toolbar.add<wb::Dropdown>(std::vector<std::string>{"Debug", "Release", "Profile"});
    config.setSelected(0);
    config.setAccessibleName("Build configuration");
    config.setTooltip("Build configuration");
    config.layout().preferred.w = 110;
}

void CodeIde::buildExplorer() {
    explorer_ = &space_->addPanel("explorer", "Explorer", {"", wb::DockSide::Left, 0.19f});
    explorer_->layout().minSize.w = 140;
    // The project's items: a folder per path prefix, created as the files are met (the samples
    // are listed folders first).
    const wb::ItemKey root = store_->add(wb::kRootItem, "starfall");
    itemOf_[""] = root;
    for (const Sample& s : code_ide::samples()) {
        wb::ItemKey parent = root;
        std::size_t from = 0;
        for (std::size_t slash = s.path.find('/'); slash != std::string_view::npos; slash = s.path.find('/', from)) {
            const std::string folder(s.path.substr(0, slash));
            auto it = itemOf_.find(folder);
            if (it == itemOf_.end())
                it = itemOf_.emplace(folder, store_->add(parent, std::string(s.path.substr(from, slash - from)))).first;
            parent = it->second;
            from = slash + 1;
        }
        const wb::ItemKey item = store_->add(parent, std::string(s.path.substr(from)));
        itemOf_[std::string(s.path)] = item;
        sampleOf_[item] = &s;
    }
    tree_ = &explorer_->add<wb::TreeView>();
    tree_->setModel(store_);
    tree_->setAccessibleName("Project files");
    tree_->layout().stretch = 1;
    tree_->expand(root);
    for (const auto& f : files_) expandTo(f->sample->path);
    conns_.emplace_back(tree_->activated.connect([this](wb::ItemKey key) {
        const auto it = sampleOf_.find(key);
        if (it == sampleOf_.end()) return;  // a folder: the tree expands it
        if (it->second->source.empty())
            notify(std::string(code_ide::fileName(it->second->path)) + " is not a text file", wb::ToastKind::Info);
        else
            openFile(*it->second);
    }));
}

void CodeIde::buildBottomPanels(wb::DockPanel& anchor) {
    console_ = &space_->addPanel("console", "Console", {anchor.id(), wb::DockSide::Bottom, 0.3f});
    log_ = &console_->add<wb::TextEdit>();
    log_->setReadOnly(true).setLineNumbers(false);
    log_->setAccessibleName("Console");
    log_->setTag("code");  // the code font
    log_->layout().stretch = 1;
    // The log's colours: a span layer of the example's own classes.
    logSpans_ = log_->spanLayer("build-log");
    logError_ = log_->spanClass("log-error");
    logWarning_ = log_->spanClass("log-warning");
    logOk_ = log_->spanClass("log-ok");
    logDim_ = log_->spanClass("log-dim");
    logCommand_ = log_->spanClass("log-command");
    log_->setSpanStyle("log-error", wb::TextSpanStyle{.foreground = wb::Color::fromHex(0xF2545BFF)});
    log_->setSpanStyle("log-warning", wb::TextSpanStyle{.foreground = wb::Color::fromHex(0xE0A33AFF)});
    log_->setSpanStyle("log-ok", wb::TextSpanStyle{.foreground = wb::Color::fromHex(0x3FB950FF)});
    log_->setSpanStyle("log-dim", wb::TextSpanStyle{.foreground = wb::Color::fromHex(0x8A90A0FF)});
    log_->setSpanStyle("log-command", wb::TextSpanStyle{.foreground = wb::Color::fromHex(0x9D8CFFFF)});

    problems_ = &space_->addPanel("problems", "Problems", {"console", wb::DockSide::Center});
    problemsTable_ = &problems_->add<wb::TableView>();
    problemsTable_->setColumns({
        {.title = "Severity", .sortable = false, .sizing = wb::ColumnSizing::FitContent},
        {.title = "Description", .sortable = false, .sizing = wb::ColumnSizing::Stretch},
        {.title = "File", .sortable = false, .sizing = wb::ColumnSizing::FitContent},
        {.title = "Position", .sortable = false, .sizing = wb::ColumnSizing::FitContent},
    });
    problemsTable_->setModel(problemsModel_);
    problemsTable_->setAccessibleName("Problems");
    problemsTable_->layout().stretch = 1;
    // Unsorted, a row's key is its index in the model.
    conns_.emplace_back(problemsTable_->body().activated.connect([this](wb::ItemKey key) {
        if (key < problemsModel_->rows().size()) jumpTo(problemsModel_->rows()[key]);
    }));
}

void CodeIde::buildStatusBar(wb::Widget& page) {
    auto& bar = page.add<wb::Panel>();
    bar.setTag("status-bar");
    auto& row = bar.add<wb::Row>();
    row.setSpacing(20);
    auto label = [&row](const char* text) -> wb::Label& {
        auto& l = row.add<wb::Label>(text);
        l.setTag("status");
        return l;
    };
    label("starfall");
    problemsLabel_ = &label("");
    row.add<wb::Widget>().layout().stretch = 1;
    cursorLabel_ = &label("");
    indentLabel_ = &label("Spaces: 4");
    label("UTF-8");
    label("LF");
    languageLabel_ = &label("");
}

CodeIde::OpenFile* CodeIde::fileOf(const wb::DockPanel* panel) {
    for (const auto& f : files_)
        if (f->panel == panel) return f.get();
    return nullptr;
}

const CodeIde::OpenFile* CodeIde::fileFor(std::string_view path) const {
    for (const auto& f : files_)
        if (f->sample->path == path) return f.get();
    return nullptr;
}

CodeIde::OpenFile* CodeIde::openFile(const Sample& s) {
    for (const auto& f : files_) {
        if (f->sample != &s) continue;
        space_->showPanel(*f->panel);
        f->panel->activate();
        setCurrent(f.get());
        return f.get();
    }
    // Into the stack of the open file shown last (the editor area), else of any open file, else
    // beside the Explorer.
    const wb::DockPanel* beside = current_ && current_->panel->isOpen() ? current_->panel : nullptr;
    for (std::size_t i = files_.size(); !beside && i > 0; --i)
        if (files_[i - 1]->panel->isOpen()) beside = files_[i - 1]->panel;
    wb::DockPlacement where;
    if (beside)
        where = {beside->id(), wb::DockSide::Center};
    else if (explorer_ && explorer_->isOpen())
        where = {explorer_->id(), wb::DockSide::Right, 0.8f};
    auto file = std::make_unique<OpenFile>();
    file->sample = &s;
    const std::string name(code_ide::fileName(s.path));
    file->panel = &space_->addPanel("file:" + std::string(s.path), name, std::move(where));
    file->panel->setTooltip(std::string(s.path));
    file->edit = &file->panel->add<wb::TextEdit>(s.source);
    file->edit->setAccessibleName(name);
    file->edit->setIndentUsingSpaces(true, 4);
    file->edit->addGutter("breakpoints", 14, -200);
    file->edit->layout().stretch = 1;

    const std::shared_ptr<const wb::code::Lexer> lexer = wb::code::lexerForPath(s.path);
    file->language = languageName(s, lexer.get());
    file->code = std::make_unique<wb::code::CodeEditor>(
        *file->edit, wb::code::CodeOptions{.uri = "file:///starfall/" + std::string(s.path), .lexer = lexer});
    OpenFile* f = file.get();
    conns_.emplace_back(f->code->diagnosticsChanged.connect([this] { refreshProblems(); }));
    conns_.emplace_back(f->edit->selectionChanged.connect([this, f] {
        if (f == current_) refreshStatus();
    }));
    conns_.emplace_back(f->edit->edited.connect([f] {
        if (f->modified) return;
        f->modified = true;
        f->panel->setTitle(std::string(code_ide::fileName(f->sample->path)) + std::string(kModifiedMark));
    }));
    conns_.emplace_back(f->edit->gutterPressed.connect(
        [this, f](std::string_view gutter, std::size_t line, const wb::PointerEvent& e) {
            if (gutter == "breakpoints" && e.button == 0) toggleBreakpoint(*f, line);
        }));
    files_.push_back(std::move(file));
    // Added after the connections, so the diagnostics it publishes on open reach Problems.
    f->code->addService(std::make_shared<code_ide::StarfallService>(ctx_));

    expandTo(s.path);  // the Explorer shows where it is
    f->panel->activate();
    setCurrent(f);
    return f;
}

void CodeIde::expandTo(std::string_view path) {
    if (!tree_) return;
    for (std::size_t slash = path.find('/'); slash != std::string_view::npos; slash = path.find('/', slash + 1))
        tree_->expand(itemOf_.find(path.substr(0, slash))->second);  // find: at(string_view) is C++26
}

void CodeIde::toggleBreakpoint(OpenFile& f, std::size_t line) {
    if (f.edit->gutterMarker("breakpoints", line))
        f.edit->setGutterMarker("breakpoints", line, std::nullopt);
    else
        f.edit->setGutterMarker("breakpoints", line,
                                wb::GutterMarker{.cls = "breakpoint", .icon = std::nullopt, .text = {},
                                                 .tooltip = "Breakpoint (F9 or a click toggles it)"});
}

void CodeIde::setCurrent(OpenFile* f) {
    current_ = f;
    if (f && tree_) {
        if (const auto it = itemOf_.find(f->sample->path); it != itemOf_.end()) {
            wb::ItemSelection sel;
            sel.add(it->second, it->second);
            tree_->setSelection(std::move(sel));
            tree_->setCurrent(it->second);
        }
    }
    refreshStatus();
}

void CodeIde::refreshStatus() {
    if (!current_) {
        cursorLabel_->setText("");
        languageLabel_->setText("");
        return;
    }
    const wb::TextPosition caret = current_->edit->caret();
    cursorLabel_->setText("Ln " + std::to_string(caret.line + 1) + ", Col " + std::to_string(caret.column + 1));
    indentLabel_->setText("Spaces: " + std::to_string(current_->edit->indentWidth()));
    languageLabel_->setText(current_->language);
}

void CodeIde::refreshProblems() {
    std::vector<ProblemsModel::Row> rows;
    std::size_t errors = 0, warnings = 0;
    for (const auto& f : files_) {
        const std::vector<wb::code::Diagnostic> diagnostics = f->code->diagnostics();
        for (const wb::code::Diagnostic& d : diagnostics) {
            (d.severity == wb::code::Severity::Error ? errors : warnings) += 1;
            rows.push_back({d.severity, d.message, std::string(code_ide::fileName(f->sample->path)), d.range.start,
                            std::string(f->sample->path)});
        }
    }
    problemsModel_->setRows(std::move(rows));
    auto plural = [](std::size_t n, const char* word) {
        return std::to_string(n) + " " + word + (n == 1 ? "" : "s");
    };
    problemsLabel_->setText(plural(errors, "error") + "   " + plural(warnings, "warning"));
    if (problems_) {
        const std::size_t total = errors + warnings;
        problems_->setTitle(total ? "Problems (" + std::to_string(total) + ")" : "Problems");
    }
}

void CodeIde::jumpTo(const ProblemsModel::Row& r) {
    const Sample* s = code_ide::findSample(r.path);
    if (!s) return;
    OpenFile* f = openFile(*s);
    f->edit->setSelection({r.at, r.at});
    f->edit->revealPosition(r.at);
    f->edit->focus();
    refreshStatus();
}

std::vector<std::string> CodeIde::buildLog() const {
    std::vector<std::string> out{
        "> cmake --build build --target starfall --config Debug",
        "[1/9] Building CXX object CMakeFiles/starfall.dir/src/math/vec2.cpp.o",
        "[2/9] Building CXX object CMakeFiles/starfall.dir/src/audio.cpp.o",
        "[3/9] Building CXX object CMakeFiles/starfall.dir/src/world.cpp.o",
        "[4/9] Building CXX object CMakeFiles/starfall.dir/src/physics.cpp.o",
        "src/physics.cpp:88:14: warning: unused variable 'restitution' [-Wunused-variable]",
        "[5/9] Building CXX object CMakeFiles/starfall.dir/src/main.cpp.o",
        "[6/9] Building CXX object CMakeFiles/starfall.dir/src/game.cpp.o",
    };
    std::size_t errors = 0;
    for (const auto& f : files_) {
        if (f->language != "C++") continue;
        const std::vector<wb::code::Diagnostic> diagnostics = f->code->diagnostics();
        for (const wb::code::Diagnostic& d : diagnostics) {
            if (d.severity != wb::code::Severity::Error) continue;
            if (errors++ == 0) out.push_back("FAILED: CMakeFiles/starfall.dir/" + std::string(f->sample->path) + ".o");
            const std::size_t line = d.range.start.line, column = d.range.start.column;
            out.push_back(std::string(f->sample->path) + ":" + std::to_string(line + 1) + ":" +
                          std::to_string(column + 1) + ": error: " + d.message);
            // The source line and a marker under the range, as compilers print them.
            const std::string number = std::to_string(line + 1);
            const std::string gutter(std::max<std::size_t>(5, number.size() + 1), ' ');
            out.push_back(gutter.substr(number.size()) + number + " | " + f->edit->document().lineText(line));
            const std::size_t width =
                d.range.end.line == line && d.range.end.column > column ? d.range.end.column - column : 1;
            out.push_back(gutter + " | " + std::string(column, ' ') + "^" + std::string(width - 1, '~'));
        }
    }
    if (errors) {
        out.push_back("ninja: build stopped: subcommand failed.");
        out.push_back("Build failed: " + std::to_string(errors) + (errors == 1 ? " error" : " errors") +
                      ", 1 warning (2.41 s)");
    } else {
        out.push_back("[7/9] Building CXX object CMakeFiles/starfall.dir/src/hud.cpp.o");
        out.push_back("[8/9] Building CXX object CMakeFiles/starfall.dir/src/input.cpp.o");
        out.push_back("[9/9] Linking CXX executable starfall");
        out.push_back("Build succeeded: 0 errors, 1 warning (3.07 s)");
    }
    return out;
}

void CodeIde::writeLog(const std::vector<std::string>& lines, bool stream) {
    ctx_.cancelTimer(buildTimer_);
    buildTimer_ = wb::TimerId::Invalid;
    log_->setText("");
    if (!stream) {
        for (const std::string& l : lines) appendLogLine(l);
        return;
    }
    console_->activate();
    pendingLog_ = lines;
    pendingAt_ = 0;
    // One line per tick, re-armed from the timer until the log is out.
    auto step = std::make_shared<std::function<void()>>();
    *step = [this, weak = std::weak_ptr<std::function<void()>>(step)] {
        buildTimer_ = wb::TimerId::Invalid;
        if (pendingAt_ >= pendingLog_.size()) return;
        appendLogLine(pendingLog_[pendingAt_++]);
        if (const auto next = weak.lock(); next && pendingAt_ < pendingLog_.size())
            buildTimer_ = ctx_.addTimer(kBuildLineSeconds, [next] { (*next)(); });
    };
    buildTimer_ = ctx_.addTimer(kBuildLineSeconds, [step] { (*step)(); });
}

void CodeIde::appendLogLine(const std::string& text) {
    const bool empty = log_->document().length() == 0;
    log_->appendText(empty ? text : "\n" + text);
    std::uint16_t cls = 0;
    if (text.find(": error:") != std::string::npos || text.starts_with("FAILED") || text.starts_with("Build failed") ||
        text.starts_with("ninja: build stopped"))
        cls = logError_;
    else if (text.find(": warning:") != std::string::npos)
        cls = logWarning_;
    else if (text.starts_with("Build succeeded"))
        cls = logOk_;
    else if (text.starts_with(">"))
        cls = logCommand_;
    else if (text.starts_with("["))
        cls = logDim_;
    if (cls == 0) return;
    const std::size_t line = log_->document().lineCount() - 1;
    const wb::TextSpan span{0, static_cast<std::uint32_t>(text.size()), cls};
    log_->setLineSpans(logSpans_, line, {&span, 1});
}

void CodeIde::notify(std::string text, wb::ToastKind kind) {
    wb::notify(win_, std::move(text), {.kind = kind});
}

void CodeIde::afterFirstFrame() {
    OpenFile* f = nullptr;
    for (const auto& file : files_)
        if (file->sample->path == kMainFile) f = file.get();
    if (!f) return;
    if (opts_.completion) {
        f->panel->activate();
        f->edit->focus();
        if (const auto at = findText(f->edit->document(), kCompletionText, std::string_view("world_.").size())) {
            f->edit->setSelection({*at, *at});
            f->edit->revealPosition(*at);
            f->code->triggerCompletion();
        }
    }
    if (opts_.find) {
        f->panel->activate();
        f->edit->openFind(false);
        f->edit->setSearch(std::string(kFindQuery), {});
        f->edit->findNext();
    }
    refreshStatus();
}

std::string CodeIde::check() const {
    std::size_t open = 0;
    for (const auto& f : files_)
        if (f->panel->isOpen()) ++open;
    const std::size_t wanted = opts_.open.empty() || code_ide::findSample(opts_.open)->path == kMainFile ||
                                       code_ide::findSample(opts_.open)->path == kSecondFile
                                   ? 2
                                   : 3;
    if (open != wanted) return std::to_string(open) + " file tabs are open, not " + std::to_string(wanted);

    // --completion and --find bring game.cpp to the front, after any --open.
    const bool mainShown = opts_.open.empty() || opts_.completion || opts_.find;
    const Sample* expected = code_ide::findSample(mainShown ? kMainFile : std::string_view(opts_.open));
    if (!current_ || current_->sample != expected)
        return "the active file is not " + std::string(expected->path);
    const std::string language = languageName(*expected, wb::code::lexerForPath(expected->path).get());
    if (current_->language != language || languageLabel_->text() != language)
        return "the active language is '" + std::string(languageLabel_->text()) + "', not " + language;

    const OpenFile* game = fileFor(kMainFile);
    if (!game) return "game.cpp is not open";
    // The layout: the Explorer left of the editor area, the Console below it, none of them empty.
    const wb::Rect editor = current_->edit->bounds(), files = tree_->bounds(), console = log_->bounds();
    if (editor.w < 400 || editor.h < 300 || files.w < 100 || files.h < 300 || console.w < 400 || console.h < 80)
        return "a panel is too small to use";
    if (files.x + files.w > editor.x || console.y < editor.y + editor.h)
        return "the Explorer is not left of the editor or the Console not below it";
    bool error = false;
    const std::vector<wb::code::Diagnostic> diagnostics = game->code->diagnostics();
    for (const wb::code::Diagnostic& d : diagnostics)
        if (d.severity == wb::code::Severity::Error && d.message.find("findEntity") != std::string::npos) error = true;
    if (!error) return "game.cpp has no 'findEntity' error";
    // The error is in the middle of the view (opening the file centred it), and the breakpoint
    // near it is in view.
    const auto [firstShown, endShown] = game->edit->visibleLines();
    const std::size_t errorLine = diagnostics.front().range.start.line;
    if (current_ == game && (errorLine < firstShown || errorLine >= endShown))
        return "game.cpp's error line " + std::to_string(errorLine + 1) + " is not in view (lines " +
               std::to_string(firstShown + 1) + "-" + std::to_string(endShown) + ")";
    if (current_ == game && !opts_.completion && !opts_.find) {
        // Centred: as many lines shown above it as below, give or take the partly shown ones.
        const auto above = static_cast<long long>(errorLine - firstShown);
        const auto below = static_cast<long long>(endShown - errorLine - 1);
        if (above - below > 2 || below - above > 2)
            return "game.cpp's error line " + std::to_string(errorLine + 1) + " is not centred (lines " +
                   std::to_string(firstShown + 1) + "-" + std::to_string(endShown) + ")";
    }
    if (current_ == game && !opts_.completion && !opts_.find &&
        !cursorLabel_->text().starts_with("Ln " + std::to_string(errorLine + 1) + ","))
        return "the status bar shows '" + cursorLabel_->text() + "', not the caret on the error line";
    bool listed = false;
    for (const ProblemsModel::Row& r : problemsModel_->rows())
        if (r.path == kMainFile && r.severity == wb::code::Severity::Error) listed = true;
    if (!listed) return "Problems does not list game.cpp's error";
    if (problemsModel_->rowCount() < 2) return "Problems lists fewer than the two opening diagnostics";
    const auto bp = findText(game->edit->document(), kBreakpointText, 0);
    if (!bp || !game->edit->gutterMarker("breakpoints", bp->line)) return "game.cpp has no breakpoint";
    if (current_ == game && (bp->line < firstShown || bp->line >= endShown)) return "game.cpp's breakpoint is not in view";
    if (log_->document().lineCount() < 10) return "the Console holds no build log";

    const auto item = itemOf_.find(expected->path);
    if (item == itemOf_.end() || !tree_->isSelected(item->second))
        return "the Explorer does not select " + std::string(expected->path);
    // Every open file's folders are expanded, so its row is shown.
    for (const auto& f : files_)
        for (std::size_t slash = f->sample->path.find('/'); slash != std::string_view::npos;
             slash = f->sample->path.find('/', slash + 1))
            if (!tree_->isExpanded(itemOf_.find(f->sample->path.substr(0, slash))->second))
                return "the Explorer's folders are not expanded to " + std::string(f->sample->path);

    if (opts_.completion) {
        if (!game->code->completionOpen()) return "--completion: the completion list is not open";
        const std::vector<std::string> labels = game->code->completionLabels();
        if (std::find(labels.begin(), labels.end(), "spawn") == labels.end())
            return "--completion: the list does not offer World::spawn";
    }
    if (opts_.find) {
        if (!game->edit->findOpen()) return "--find: the find bar is not open";
        if (game->edit->searchMatches().empty()) return "--find: the search found nothing";
    }
    return {};
}

int run(const Options& o) {
    wb::App app{wb::AppOptions{.title = "Starfall - Code IDE (WidgetBox)", .size = kWindowSize, .minSize = kMinSize}};
    std::string why;
    std::uint64_t frames = 0;
    {
        CodeIde ide(app, o);
        bool shown = false;
        for (;;) {
            // wb::App counts only the frames it draws, and an idle IDE draws only when the caret
            // blinks: a smoke run asks for a frame every iteration, so its frames pass quickly.
            if (o.exitAfter) app.context().requestRedraw();
            if (!app.iterate(true)) break;
            if (!shown && app.frameCount() >= 1) {
                shown = true;
                ide.afterFirstFrame();
            }
            if (o.exitAfter && app.frameCount() >= o.frames) app.quit(0);
        }
        frames = app.frameCount();
        if (o.exitAfter) why = frames < o.frames ? "the app quit before its frames" : ide.check();
    }
    if (!o.exitAfter) return 0;
    if (!why.empty()) {
        SDL_Log("code-ide-check-failed: %s", why.c_str());
        return 1;
    }
    SDL_Log("code-ide-ready (%llu frames)", static_cast<unsigned long long>(frames));
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    Options o;
    try {
        o = parseOptions(argc, argv);
    } catch (const UsageError& e) {
        std::fprintf(stderr, "code_ide: %s\n%s\n", e.what(), kUsage.data());
        return 2;
    }
    try {
        return run(o);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "code_ide: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
        return 1;
    }
}
