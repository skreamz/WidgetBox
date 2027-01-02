// The capture of a remapping button: BindingButton and KeyBindingButton.
#include "widgetbox/detail/binding_capture.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "access_tree_builder.hpp"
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

bool BindingCapture::going(const Context& c) const {
    const Window* const w = button_.window();
    return !w || button_.context() != &c || c.removalPending(button_) ||
           std::find(c.pendingWindows_.begin(), c.pendingWindows_.end(), w) != c.pendingWindows_.end();
}

void BindingCapture::start(ButtonPrompt& prompt, std::function<void(const CapturedInput&)> done, bool ignoresPads) {
    Context* const c = button_.context();
    if (running_ || !c) return;
    running_ = true;
    prompt.setVisible(false);
    if (OwnText::isAppSet(button_, OwnText::Text)) appButtonText_ = button_.text();
    OwnText::ruledText(button_, text());
    c->captureFor(
        button_, options,
        [this, &prompt, report = std::move(done)](const CapturedInput& r) {
            running_ = false;
            prompt.setVisible(true);
            const std::optional<std::string> before = std::exchange(appButtonText_, std::nullopt);
            // A text that the app set during the capture stays.
            if (before && !OwnText::isAppSet(button_, OwnText::Text)) button_.setText(*before);
            else showText();
            Context* const at = button_.context();
            const std::uint64_t announced = at ? AccessTreeBuilder::announcements(*at) : 0;
            const bool reached = at && at->captureReaches(button_);
            report(r);
            // An announcement of the app's own says what came of it. A button that goes may show an old
            // binding, as where the app builds its rows again.
            // Nor does one that the user can't reach any more: what covers it is what there is to hear.
            if (reached && !going(*at) && !running_ && AccessTreeBuilder::announcements(*at) == announced)
                if (std::string now = bound(prompt); !now.empty()) at->announce(std::move(now));
        },
        ignoresPads);
    // After the end of a capture that this one replaced.
    if (running_ && !going(*c) && c->captureReaches(button_)) c->announce(text());
}

std::string BindingCapture::bound(const ButtonPrompt& prompt, const std::string& name) const {
    std::string out;
    if (OwnText::isAppSet(button_, OwnText::Text)) out = button_.text();
    else if (appButtonText_) out = *appButtonText_;
    const std::string shown = prompt.accessibleName();
    if (out.empty() && shown.empty() && unbound_) return stringsOf(button_).get(StringId::BindingNone);
    if (out == name || out == shown) out.clear();
    joinSpoken(out, shown);
    return out;
}

void BindingCapture::describeAccessibility(AccessInfo& out, const ButtonPrompt& prompt) const {
    std::string name;
    if (!AccessTreeBuilder::givenNameInto(button_, name)) out.name = bound(prompt);
    // What Widget put there is the tooltip, which needs no copy, unless Button took it out again.
    static const std::string none;
    describeWith(out.description, out.description.empty() ? none : button_.tooltip(), prompt);
}

void BindingCapture::describeWith(std::string& out, const std::string& theirs, const ButtonPrompt& prompt) const {
    // In out's own storage, which the next description uses again.
    if (running_) {
        out = text();
    } else if (std::string name; AccessTreeBuilder::givenNameInto(button_, name)) {
        const std::string binding = bound(prompt, name);
        out = binding;
    } else {
        out.clear();
    }
    if (out != theirs) joinSpoken(out, theirs);
}

}  // namespace wb::detail
