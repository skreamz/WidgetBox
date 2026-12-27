#pragma once
// The library's own texts in its dialogs (internal, not installed): how dialog.cpp and
// file_dialog.cpp list them, so that they follow Context::strings.
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "own_text.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/strings.hpp"

namespace wb::detail {

struct DialogTexts {
    // The texts of d's parts. refresh() words them once they are listed.
    static OwnTextList& of(Dialog& d);
    static void refresh(Dialog& d) { d.refreshOwnTexts(); }
    // The title is the library's, unless the app set one.
    static void title(Dialog& d, StringId id);
    // A button of the app's text, or, when that is empty, of the library's.
    static Button& button(Dialog& d, std::string text, StringId own, int result, bool isDefault = false);
    // Opens a showMessage or question dialog that `done` answers.
    static Dialog& openMessage(Window& w, Dialog& d, std::function<void(int)> done);
};

// showMessage with the library's texts: `text` makes the message, `buttons` as showMessage's.
Dialog& showOwnMessage(Window& w, StringId title, std::function<std::string(const Strings&)> text,
                       const std::vector<std::pair<StringId, int>>& buttons, std::function<void(int)> done);

}  // namespace wb::detail
