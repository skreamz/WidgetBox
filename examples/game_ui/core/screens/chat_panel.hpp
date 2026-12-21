#pragma once

#include <cstddef>
#include <string_view>

#include "widgetbox/animation.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace game {

// The in-game chat: a read-only log (the last kMaxLines lines) over a TextField shown only while
// the chat is open. Opening focuses the field (at most kMaxLength characters); Enter posts its
// text as "You" and closes, Escape or pad B closes without sending. The panel fades to 40 % alpha kFadeSeconds of game time after
// the last message (the theme's Panel.chat-faded and its chat-fade animation) and comes back on
// the next one or when opened. GameUi advances it with update(dt) while in game.
//
// The typeName stays "Panel" so the theme's Panel.chat rules apply.
class ChatPanel : public wb::Panel {
public:
    static constexpr std::size_t kMaxLines = 200;
    // The longest line the field takes, in user-perceived characters.
    static constexpr std::size_t kMaxLength = 120;
    static constexpr float kFadeSeconds = 5.f;

    ChatPanel();

    // Appends "who: text" to the log (the oldest line goes past kMaxLines).
    void post(std::string_view who, std::string_view text);
    bool isOpen() const { return open_; }
    void open();
    void close();
    // The lines in the log (0 before the first post).
    std::size_t lineCount() const;
    // Game time: the fade.
    void update(float dt);
    bool faded() const { return faded_; }

    wb::TextEdit& log() { return *log_; }
    wb::TextField& field() { return *field_; }
    // Fires after a line the player typed was posted.
    wb::Signal<std::string_view> sent;
    // Fires whenever the chat opens or closes.
    wb::Signal<bool> openChanged;

    bool handleEvent(const wb::Event& e) override;

private:
    void wake();

    wb::TextEdit* log_ = nullptr;
    wb::TextField* field_ = nullptr;
    bool open_ = false;
    bool faded_ = false;
    std::size_t posted_ = 0;
    float sinceLast_ = 0;
    wb::ScopedAnimation fade_;
};

}  // namespace game
