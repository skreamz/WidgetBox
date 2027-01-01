// The capture of a remapping button: BindingButton and KeyBindingButton.
#include "widgetbox/detail/binding_capture.hpp"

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
    if (running_) button_.setText(text_);
}

void BindingCapture::stringsChanged() {
    const std::string& now = text();  // also for who keeps the reference
    if (running_) OwnText::text(button_, now);
}

void BindingCapture::start(ButtonPrompt& prompt, std::function<void(const CapturedInput&)> done, bool ignoresPads) {
    Context* const c = button_.context();
    if (running_ || !c) return;
    running_ = true;
    prompt.setVisible(false);
    OwnText::reclaim(button_, OwnText::Text);  // its end sets it empty
    OwnText::text(button_, text());
    c->captureFor(
        button_, options,
        [this, &prompt, report = std::move(done)](const CapturedInput& r) {
            running_ = false;
            prompt.setVisible(true);
            button_.setText({});
            report(r);
        },
        ignoresPads);
}

void BindingCapture::describeAccessibility(AccessInfo& out, const ButtonPrompt& prompt) const {
    if (!button_.label().empty() || running_) return;
    if (std::string name = prompt.accessibleName(); !name.empty()) out.name = std::move(name);
}

}  // namespace wb::detail
