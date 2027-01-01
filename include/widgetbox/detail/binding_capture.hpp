#pragma once

#include <functional>
#include <memory>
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
// activation starts, and what the button shows and is called meanwhile. A member of the button; the
// capture belongs to the button and goes silently with it.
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

    // Starts a capture, unless one runs or the button is in no window: `prompt`, the button's child,
    // hides until it ends. Then `done` runs. With ignoresPads a pad's input is swallowed without
    // ending it, but for Back.
    void start(ButtonPrompt& prompt, std::function<void(const CapturedInput&)> done, bool ignoresPads = false);

    // The button's hooks of the same names, after its base's.
    void stringsChanged();
    void describeAccessibility(AccessInfo& out, const ButtonPrompt& prompt) const;

private:
    Button& button_;
    StringId textId_;
    mutable std::string text_;        // the app's or, made from textFrom_, the library's
    mutable std::shared_ptr<const Strings> textFrom_;
    bool appText_ = false;            // the app set text_
    bool running_ = false;
};

}  // namespace wb::detail
