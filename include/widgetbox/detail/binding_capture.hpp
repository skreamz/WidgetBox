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
    void start(ButtonPrompt& prompt, std::function<void(const CapturedInput&)> done, bool ignoresPads = false);

    // The button's hooks of the same names, after its base's. `named`: hasAccessibleNameOverride().
    void stringsChanged();
    // Whether its arrange() must ask for afterLayout(): made before it was in a window.
    bool outdated() const;
    void afterLayout();
    void describeAccessibility(AccessInfo& out, const ButtonPrompt& prompt, bool named) const;
    // Its description with `theirs`, the app's or an invalid reason: the binding goes before it when
    // the app named the button, for then the name doesn't say it.
    void describeWith(std::string& out, const std::string& theirs, const ButtonPrompt& prompt, bool named) const;

private:
    void showText();  // the button's own, while no capture runs
    std::string said(const ButtonPrompt& prompt) const;  // what the button shows now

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
