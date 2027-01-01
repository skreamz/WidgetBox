#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "widgetbox/accessibility.hpp"
#include "widgetbox/input_capture.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {
class ButtonPrompt;
}

namespace wb::detail {

// What BindingButton and KeyBindingButton share (internal): the capture that the button's
// activation starts, and what the button shows and says, meanwhile and without a binding. A member of
// the button; the capture belongs to the button and goes silently with it.
class BindingCapture {
public:
    // `text`: the library's own text to show while it captures.
    BindingCapture(Button& button, StringId text);
    BindingCapture(const BindingCapture&) = delete;
    BindingCapture& operator=(const BindingCapture&) = delete;

    InputCaptureOptions options;

    bool running() const { return running_; }
    // The app's capturing text, else the library's in the button's language.
    const std::string& text() const;
    void setText(std::string text);

    // With nothing bound the button's text says so, unless the app set one.
    void setUnbound(bool unbound);

    // Starts a capture, unless one runs or the button is in no window: `prompt`, the button's child,
    // hides until it ends, and the button's text comes back. Then `done` runs. With ignoresPads a pad's
    // input is swallowed without ending it, but for Back.
    // The start and the end are announced once each, for only an announcement is sent on every platform:
    // none tells a screen reader of a new description, and only some of a new name. The name doesn't
    // change meanwhile. At the end `done` may give a button that the app didn't name a new one, which a
    // reader may then say beside the announcement. A button that is going() says nothing, nor does one
    // whose capture ends because it can't be reached (Context::captureReaches).
    void start(ButtonPrompt& prompt, std::function<void(const CapturedInput&)> done, bool ignoresPads = false);

    // The button's hooks of the same names, after its base's.
    void stringsChanged();
    // Whether its arrange() must ask for afterLayout(): made before it was in a window.
    bool outdated() const;
    void afterLayout();
    void describeAccessibility(AccessInfo& out, const ButtonPrompt& prompt) const;
    // Its description with `theirs`, the app's or an invalid reason. Before it goes what the name
    // doesn't say: the capturing text during a capture, else the binding if the app named the button.
    void describeWith(std::string& out, const std::string& theirs, const ButtonPrompt& prompt) const;

private:
    // Whether the button or its window waits to be removed, or the button has left c already.
    bool going(const Context& c) const;
    void showText();  // the button's own, while no capture runs
    // What the button shows while no capture runs: the app's text, unless it is `name`, and the prompt's.
    std::string bound(const ButtonPrompt& prompt, const std::string& name = {}) const;

    Button& button_;
    StringId textId_;
    mutable std::string text_;        // the app's or, made from textFrom_, the library's
    mutable std::shared_ptr<const Strings> textFrom_;
    bool appText_ = false;            // the app set text_
    bool running_ = false;
    bool unbound_ = false;
    std::shared_ptr<const Strings> shownFrom_;  // what the button's own text was made from
    std::optional<std::string> appButtonText_;  // while a capture runs: the text the app had set
};

}  // namespace wb::detail
