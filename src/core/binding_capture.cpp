// The capture of a remapping button: BindingButton and KeyBindingButton.
#include "widgetbox/detail/binding_capture.hpp"

#include <optional>
#include <string>
#include <utility>

#include "own_text.hpp"
#include "widgetbox/button_prompt.hpp"
#include "widgetbox/context.hpp"

namespace wb::detail {

BindingCapture::BindingCapture(Button& button, StringId text)
    : button_(button), textId_(text), text_(englishStrings().get(text)) {}

// A copy, for a caller may keep the reference: the next setStrings frees the table.
const std::string& BindingCapture::text() const {
    if (!appText_ && textOutdated(textFrom_, button_)) {
        text_ = stringsOf(button_).get(textId_);
        noteTable(textFrom_, button_);
    }
    return text_;
}

void BindingCapture::setText(std::string text) {
    if (appText_ && text_ == text) return;
    appText_ = true;
    text_ = std::move(text);
    if (running_) OwnText::text(button_, text_);
}

void BindingCapture::setUnbound(bool unbound) {
    unbound_ = unbound;
    showText();
}

void BindingCapture::showText() {
    if (running_) return;
    noteTable(shownFrom_, button_);
    OwnText::text(button_, unbound_ ? stringsOf(button_).get(StringId::BindingNone) : std::string());
}

void BindingCapture::stringsChanged() {
    const std::string& now = text();  // also for who keeps the reference
    if (running_) OwnText::text(button_, now);
    else showText();
}

bool BindingCapture::outdated() const { return unbound_ && !running_ && textOutdated(shownFrom_, button_); }

void BindingCapture::afterLayout() {
    if (outdated()) showText();
}

void BindingCapture::start(ButtonPrompt& prompt, std::function<void(const CapturedInput&)> done, bool ignoresPads) {
    Context* const c = button_.context();
    if (running_ || !c) return;
    running_ = true;
    prompt.setVisible(false);
    if (OwnText::isAppSet(button_, OwnText::Text)) appButtonText_ = button_.text();
    OwnText::ruledText(button_, text());
    c->announce(text());
    c->captureFor(
        button_, options,
        [this, &prompt, report = std::move(done)](const CapturedInput& r) {
            running_ = false;
            prompt.setVisible(true);
            const std::optional<std::string> before = std::exchange(appButtonText_, std::nullopt);
            // A text that the app set during the capture stays.
            if (before && !OwnText::isAppSet(button_, OwnText::Text)) button_.setText(*before);
            else showText();
            report(r);
        },
        ignoresPads);
}

std::string BindingCapture::said(const ButtonPrompt& prompt) const {
    if (running_) return text();
    if (std::string name = prompt.accessibleName(); !name.empty()) return name;
    if (!button_.text().empty()) return button_.text();
    return unbound_ ? stringsOf(button_).get(StringId::BindingNone) : std::string();
}

void BindingCapture::describeAccessibility(AccessInfo& out, const ButtonPrompt& prompt, bool named) const {
    if (named || !button_.label().empty()) describeWith(out.description, std::string(out.description), prompt, named);
    else out.name = said(prompt);
}

void BindingCapture::describeWith(std::string& out, const std::string& theirs, const ButtonPrompt& prompt,
                                  bool named) const {
    std::string first = named || !button_.label().empty() ? said(prompt) : std::string();
    if (!first.empty() && !theirs.empty() && first != theirs) {
        const bool ended = first.ends_with('.') || first.ends_with("\u2026");
        first += ended ? " " : ". ";
        first += theirs;
    } else if (first.empty()) {
        first = theirs;
    }
    out = std::move(first);
}

}  // namespace wb::detail
