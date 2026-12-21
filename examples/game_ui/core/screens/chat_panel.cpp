#include "core/screens/chat_panel.hpp"

#include <string>
#include <variant>

#include "widgetbox/context.hpp"
#include "widgetbox/theme.hpp"

namespace game {

ChatPanel::ChatPanel() {
    setTag("chat");
    setSpacing(6);
    log_ = &add<wb::TextEdit>();
    // The log takes no focus: the HUD has no focusable widget while the chat is closed (the input
    // ownership rule), and a click on the log must not steal the field's focus while it is open.
    log_->setFocusable(false);
    log_->setTag("chat-log");
    log_->setAccessibleName("Chat");
    log_->setReadOnly(true);
    log_->setLineLimit(kMaxLines);
    log_->setWrapMode(wb::WrapMode::Viewport);
    log_->setHeightInLines(6, 6);
    log_->layout().stretch = 1;
    field_ = &add<wb::TextField>();
    field_->setPlaceholder("Say something");
    // A chat line is short: typing stops at the limit and a longer paste is cut. On a phone the
    // Return key reads Send (where the backend can label it), and Done lets the keyboard close
    // once the line is sent.
    field_->setMaxLength(kMaxLength);
    field_->setReturnKey(wb::ReturnKey::Send);
    field_->setReturnAction(wb::ReturnAction::Done);
    field_->setVisible(false, wb::Transition::Immediate);
    field_->onSubmit([this](const std::string& text) {
        if (!text.empty()) {
            post("You", text);
            sent.emit(text);
        }
        close();
    });
}

void ChatPanel::post(std::string_view who, std::string_view text) {
    std::string line;
    line.reserve(who.size() + text.size() + 3);
    if (posted_ > 0) line += '\n';
    line.append(who).append(": ").append(text);
    log_->appendText(line);
    ++posted_;
    wake();
}

std::size_t ChatPanel::lineCount() const { return posted_ == 0 ? 0 : log_->document().lineCount(); }

void ChatPanel::open() {
    if (open_) return;
    open_ = true;
    wake();
    field_->setVisible(true, wb::Transition::Immediate);
    field_->focus();
    openChanged.emit(true);
}

void ChatPanel::close() {
    if (!open_) return;
    open_ = false;
    field_->setText("");
    field_->setVisible(false, wb::Transition::Immediate);
    sinceLast_ = 0;
    openChanged.emit(false);
}

void ChatPanel::update(float dt) {
    if (open_ || faded_ || posted_ == 0 || !(dt > 0)) return;
    sinceLast_ += dt;
    if (sinceLast_ < kFadeSeconds) return;
    faded_ = true;
    setTag("chat-faded");
    if (auto a = theme().animation("chat-fade"); a && context()) fade_ = context()->animator().start(*this, std::move(a));
}

// Back to full strength: a new message, or the chat opening.
void ChatPanel::wake() {
    sinceLast_ = 0;
    if (!faded_) return;
    faded_ = false;
    fade_ = {};  // stops the fade where it is
    setOpacity(1);
    setTag("chat");
}

// Escape or pad B (bubbling from the field) closes without sending.
bool ChatPanel::handleEvent(const wb::Event& e) {
    if (!open_) return wb::Panel::handleEvent(e);
    if (const auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down && !k->repeat && k->key == wb::Key::Escape) {
        close();
        return true;
    }
    if (const auto* g = std::get_if<wb::GamepadEvent>(&e); g && g->down && !g->repeat && g->button == wb::GamepadButton::B) {
        close();
        return true;
    }
    return wb::Panel::handleEvent(e);
}

}  // namespace game
