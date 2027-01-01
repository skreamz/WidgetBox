#include "core/controls.hpp"

namespace game {

const char* actionName(Action a) {
    switch (a) {
        case Action::Fire: return "Fire";
        case Action::Use: return "Use";
        case Action::Chat: return "Chat";
        case Action::Inventory: return "Inventory";
        case Action::Pause: return "Pause";
        case Action::Forward: return "Move forward";
        case Action::Back: return "Move back";
        case Action::Left: return "Move left";
        case Action::Right: return "Move right";
        case Action::TurnLeft: return "Turn left";
        case Action::TurnRight: return "Turn right";
        case Action::Look: return "Look around";
        case Action::Jump: return "Jump";
        case Action::Sprint: return "Sprint";
    }
    return "";
}

Controls::Controls() {
    const auto key = [this](Action a, wb::Key place) {
        bindings_[static_cast<std::size_t>(a)] = wb::InputBinding{.input = place, .physical = true};
    };
    const auto mouse = [this](Action a, wb::MouseButton b) {
        bindings_[static_cast<std::size_t>(a)] = wb::InputBinding{.input = b};
    };
    mouse(Action::Fire, wb::MouseButton::Primary);
    key(Action::Use, wb::Key::E);
    key(Action::Chat, wb::Key::T);
    key(Action::Inventory, wb::Key::I);
    key(Action::Pause, wb::Key::Escape);
    key(Action::Forward, wb::Key::W);
    key(Action::Back, wb::Key::S);
    key(Action::Left, wb::Key::A);
    key(Action::Right, wb::Key::D);
    key(Action::TurnLeft, wb::Key::Left);
    key(Action::TurnRight, wb::Key::Right);
    mouse(Action::Look, wb::MouseButton::Secondary);
    key(Action::Jump, wb::Key::Space);
    key(Action::Sprint, wb::Key::LeftCtrl);
}

std::optional<Action> Controls::bind(Action a, const wb::InputBinding& b) {
    std::optional<wb::InputBinding>& mine = bindings_[static_cast<std::size_t>(a)];
    if (mine == b) return std::nullopt;
    std::optional<Action> loser;
    for (std::size_t i = 0; i < kActionCount; ++i)
        if (bindings_[i] == b) {
            bindings_[i].reset();
            loser = static_cast<Action>(i);
        }
    mine = b;
    changed.emit();
    return loser;
}

}  // namespace game
