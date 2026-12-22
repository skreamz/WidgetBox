// Text drag and drop shared by TextField and TextEdit (text_drag.hpp).
#include "text_drag.hpp"

#include <string>
#include <utility>
#include <vector>

#include "widgetbox/detail/text_layout.hpp"

namespace wb::detail {

bool TextDragState::canArm(const PointerEvent& p) {
    return (p.type == PointerType::Mouse || p.type == PointerType::Pen) && p.button == 0 && p.clicks <= 1 &&
           !p.mods.shift && !p.mods.alt;
}

void TextDragState::arm(const PointerEvent& p) {
    armed = true;
    type = p.type;
    id = p.pointerId;
    pos = p.pos;
}

bool TextDragState::passed(const PointerEvent& p) const {
    const Vec2 d = p.pos - pos;
    return d.x * d.x + d.y * d.y > kDragThreshold * kDragThreshold;
}

void prepareTextDrag(DragData& data, DragOptions& options, std::string text, bool copyOnly, TextDragState& state,
                     std::function<void()> movedOut) {
    options.allowed = copyOnly ? static_cast<std::uint8_t>(DropAction::Copy) : DropAction::Copy | DropAction::Move;
    options.label = textDragLabel(text);
    // Runs only while the source lives (drag_drop.hpp), so the state is still there.
    options.finished = [&state, onMovedOut = std::move(movedOut)](const DragResult& r) {
        state.active = false;
        const bool self = std::exchange(state.droppedOnSelf, false);
        if (r.action == DropAction::Move && !self && onMovedOut) onMovedOut();
    };
    data.setText(std::string(kTextFormat), std::move(text));
    state.active = true;
    state.droppedOnSelf = false;
}

std::optional<std::string_view> dragText(const DragEvent& e) { return e.data.text(kTextFormat); }

DropAction textDropAction(const DragEvent& e, const Widget& self) {
    // An OS drag (text, or no data yet: it names the text only at the drop), or an in-app drag of
    // plain text alone (a text widget's, an app's plain-text drag). A drag with formats of its own
    // (an item view's rows, an app's assets) is left to the ancestors.
    if (e.fromOs) {
        if (!dragText(e) && !e.data.formats().empty()) return DropAction::Ignore;
    } else {
        const std::vector<std::string> formats = e.data.formats();
        if (formats.size() != 1 || formats.front() != kTextFormat) return DropAction::Ignore;
    }
    const auto pick = [&](DropAction first, DropAction second) {
        if (allowsAction(e.allowed, first)) return first;
        if (allowsAction(e.allowed, second)) return second;
        return DropAction::Ignore;
    };
    if (e.source == &self) return e.proposed == DropAction::Move ? pick(DropAction::Move, DropAction::Copy)
                                                                 : pick(DropAction::Copy, DropAction::Move);
    return pick(DropAction::Copy, DropAction::Move);
}

std::string textDragLabel(std::string_view text) {
    constexpr std::size_t kMax = 32;
    const std::string_view line = text.substr(0, text.find_first_of("\r\n"));
    std::size_t i = 0, n = 0;
    while (i < line.size() && n < kMax) {
        decodeUtf8(line, i);
        ++n;
    }
    std::string out(line.substr(0, i));
    if (i < line.size() || line.size() < text.size()) out += "\u2026";
    return out;
}

}  // namespace wb::detail
