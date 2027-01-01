// The AT-SPI Text and EditableText interfaces of a node (Layer 4f), and the spans its TextChanged
// signals carry: the halves of the Linux bridge (access_atspi.cpp) that speak text. Linux only;
// they read and write D-Bus messages through the runtime-loaded libdbus (dbus_loader.hpp) and
// make no OS call of their own.
//
// Offsets on the bus are code points (codePointOffset, byteOfCodePoint); the node's selection
// offsets and the SetSelection action's are UTF-8 bytes into its value.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <widgetbox/accessibility.hpp>

#include "dbus_loader.hpp"

namespace wb::native::detail::atspi_text {

inline constexpr const char* kIfText = "org.a11y.atspi.Text";
inline constexpr const char* kIfEditableText = "org.a11y.atspi.EditableText";

// The roles atspiInterfaces can give Text: TextField, TextArea and SpinButton (always), Text,
// Status, Heading and Link (with a value or a name). The bridge tracks all of these nodes' text for TextChanged even
// while it is empty, so the first character typed into an empty field is reported (and a label
// that gains a name reports it as an insert).
bool isTextRole(AccessRole r);

// The text the Text interface serves: the value; a Text, Status, Heading or Link node without one
// serves its name (a label's text). selectionStart / selectionEnd: the node's, as bytes into that text, or
// -1 when it is the name or the node has none.
struct NodeText {
    std::string_view text;
    int selectionStart = -1, selectionEnd = -1;
};
NodeText nodeText(const AccessInfo& info);

// What a Text or EditableText call needs of its node besides its description.
struct TextCall {
    const AccessInfo& info;
    // The node's {x, y, width, height} in an AT-SPI coordinate type (Component.GetExtents').
    std::function<std::array<int, 4>(std::uint32_t)> extents;
    // Posts an action of the node (Shared::postAccessAction).
    std::function<void(AccessAction, const AccessArgs&)> post;
};

// Text's properties: CharacterCount and CaretOffset (the caret is selectionEnd, -1 when none).
std::vector<std::string_view> textPropertyNames();
void writeTextProperty(dbus::Writer& w, const AccessInfo& info, std::string_view name);

// A Text or EditableText method call. Returns an error name (UnknownMethod, InvalidArgs), or null
// with the reply's arguments written to `w`.
const char* textMethod(DBusMessage* call, std::string_view member, const TextCall& t, dbus::Writer& w);
const char* editableTextMethod(DBusMessage* call, std::string_view member, const TextCall& t, dbus::Writer& w);

// One change of a text: the span between the common prefix and the common suffix of `before` and
// `after` (both snapped back to code point boundaries), removed from before and put in after.
// offset is in code points; removedLength and insertedLength count code points.
struct TextChange {
    int offset = 0;
    std::string removed, inserted;
    int removedLength = 0, insertedLength = 0;
};
TextChange textChange(std::string_view before, std::string_view after);

}  // namespace wb::native::detail::atspi_text
