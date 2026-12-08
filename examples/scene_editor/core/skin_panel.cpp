#include <format>
#include <string>
#include <utility>

#include <widgetbox/dialog.hpp>
#include <widgetbox/theme_file.hpp>
#include <widgetbox/toolbar.hpp>

#include "core/format.hpp"

#include "core/panels.hpp"

namespace scene_editor {

namespace {

/// The seconds after the last edit before the source is parsed again.
constexpr double kReparseDelay = 0.3;

std::string fileName(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

}  // namespace

SkinPanel::SkinPanel(wb::Context& ctx, wb::DockPanel& panel, std::string path,
                     std::function<void(std::shared_ptr<const wb::Theme>)> apply, std::function<void(std::string)> log)
    : ctx_(ctx), panel_(panel), path_(std::move(path)), apply_(std::move(apply)), log_(std::move(log)),
      theme_(wb::themes::dark()) {
    panel.setTooltip(fileName(path_));
    auto& body = panel.add<wb::Column>();
    body.setSpacing(4).setPadding({6, 6, 6, 6});
    body.layout().stretch = 1;

    // Primary+S anywhere in the panel saves the skin (before File > Save, which is application-wide).
    saveCmd_ = &ctx_.commands().add("skin.save", "Save S&kin", wb::Shortcut::parse("Primary+S"));
    saveCmd_->setScope(wb::ShortcutScope::of(panel));
    saveCmd_->onTriggered([this] { save(); });
    wb::Command& reloadCmd = ctx_.commands().add("skin.reload", "Re&load Skin");
    reloadCmd.onTriggered([this] {
        wb::Window* window = panel_.window();
        if (!modified() || !window) {
            reload();
            return;
        }
        if (asking_) return;
        asking_ = true;
        // Cancel, the last button, is the default.
        wb::showMessage(*window, "Reload Skin", "The skin has unsaved changes. Discard them?",
                        {{"Discard", wb::Dialog::Accepted}, {"Cancel", wb::Dialog::Rejected}},
                        [this, alive = std::weak_ptr<bool>(alive_)](int result) {
                            if (!alive.lock()) return;
                            asking_ = false;
                            if (result == wb::Dialog::Accepted) reload();
                        });
    });

    auto& bar = body.add<wb::Row>();
    bar.setSpacing(6);
    bar.layout().crossAlign = wb::Align::Center;
    auto& tools = bar.add<wb::Toolbar>();
    tools.addCommand(*saveCmd_);
    tools.addCommand(reloadCmd);
    state_ = &bar.add<wb::Label>("");
    state_->setTag("muted");
    state_->layout().stretch = 1;

    edit_ = &body.add<wb::TextEdit>();
    edit_->setAccessibleName("Skin source");
    edit_->setLineNumbers(true).setTabWidth(4);
    edit_->setIndentUsingSpaces(true, 4);
    edit_->layout().stretch = 1;
    edit_->onEdited([this] {
        refreshTitle();
        ctx_.cancelTimer(timer_);
        timer_ = ctx_.addTimer(kReparseDelay, [this] {
            timer_ = wb::TimerId::Invalid;
            parse(true);
        });
    });
    reload();
}

SkinPanel::~SkinPanel() {
    alive_.reset();
    ctx_.cancelTimer(timer_);
    ctx_.commands().remove("skin.save");
    ctx_.commands().remove("skin.reload");
}

bool SkinPanel::reload() {
    const std::optional<std::string> text = wb::readFileBytes(path_);
    if (!text) {
        log_(std::format("Could not read the skin {}", path_));
        state_->setText("The skin file could not be read");
        return false;
    }
    ctx_.cancelTimer(timer_);
    edit_->setText(*text);
    fileEnding_ = edit_->document().lineEnding();
    markSaved(edit_->text());
    const bool ok = parse(false);
    if (ok) log_(std::format("Loaded the skin {}", path_));
    return ok;
}

bool SkinPanel::modified() const { return edit_->text() != saved_; }

bool SkinPanel::setSource(std::string text) {
    ctx_.cancelTimer(timer_);
    edit_->setText(text);
    refreshTitle();
    return parse(true);
}

bool SkinPanel::save() {
    const std::string text = edit_->text();
    std::string bytes;
    if (fileEnding_ == wb::LineEnding::CrLf) {
        bytes.reserve(text.size() + text.size() / 16);
        for (char c : text) {
            if (c == '\n') bytes.push_back('\r');
            bytes.push_back(c);
        }
    } else {
        bytes = text;
    }
    if (!writeFileBytes(path_, bytes)) {
        log_(std::format("Could not save the skin to {}", path_));
        return false;
    }
    markSaved(text);
    log_(std::format("Saved the skin to {}", path_));
    return true;
}

bool SkinPanel::parse(bool announce) {
    wb::ThemeParseOptions options;
    options.path = path_;
    options.read = [](const std::string& p) { return wb::readFileBytes(p); };
    options.resolveTextureName = [this](std::string_view name) { return ctx_.resolveTextureName(name); };
    const wb::ThemeParseResult result = wb::parseTheme(edit_->text(), options);
    for (const wb::ThemeDiagnostic& d : result.diagnostics) {
        const bool error = d.severity == wb::ThemeDiagnostic::Severity::Error;
        log_(d.line > 0 ? std::format("Skin line {}, column {}: {}: {}", d.line, d.column, error ? "error" : "warning",
                                      d.message)
                        : std::format("Skin: {}: {}", error ? "error" : "warning", d.message));
    }
    if (!result.ok()) {
        const wb::ThemeDiagnostic* first = nullptr;
        for (const wb::ThemeDiagnostic& d : result.diagnostics)
            if (d.severity == wb::ThemeDiagnostic::Severity::Error && !first) first = &d;
        state_->setText(first ? std::format("Line {}: {} (the canvas keeps the last good skin)", first->line,
                                            first->message)
                              : std::string("The skin did not parse"));
        return false;
    }
    theme_ = result.theme;
    apply_(theme_);
    state_->setText(result.diagnostics.empty() ? "Applied" : std::format("Applied, {} warning(s)", result.diagnostics.size()));
    if (announce) log_("Skin applied");
    return true;
}

void SkinPanel::markSaved(std::string text) {
    saved_ = std::move(text);
    refreshTitle();
}

void SkinPanel::refreshTitle() {
    const std::string title = modified() ? "Skin*" : "Skin";
    if (panel_.title() != title) panel_.setTitle(title);
}

}  // namespace scene_editor
