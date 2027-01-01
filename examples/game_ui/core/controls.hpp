#pragma once

#include <array>
#include <cstddef>
#include <optional>

#include "widgetbox/input_binding.hpp"
#include "widgetbox/signal.hpp"

namespace game {

// What the player can do. The first five happen at once: each is a wb::Command that GameUi registers in
// Context::commands() (and removes again), with its pad button. The others last while they are held
// and have no pad button (the sticks walk and turn). The settings screen shows them in this order.
enum class Action {
    Fire, Use, Chat, Inventory, Pause,
    Forward, Back, Left, Right, TurnLeft, TurnRight, Look, Jump, Sprint
};
// Those with a command and a pad button.
inline constexpr std::array<Action, 5> kActions{Action::Fire, Action::Use, Action::Chat, Action::Inventory,
                                                Action::Pause};
inline constexpr std::size_t kActionCount = static_cast<std::size_t>(Action::Sprint) + 1;

// The action's name, as the settings and the prompts show it.
const char* actionName(Action a);

// The key, mouse button or turn of the wheel that each action is bound to. Keys are bound by their place
// on the keyboard, so the defaults (W, A, S and D walk) lie under the same fingers on every keyboard,
// and two actions never have one key under two names. GameUi owns one; the HUD tests its input with
// it and the settings screen changes it. (A game that saves them writes wb::InputBinding::save.)
class Controls {
public:
    Controls();
    Controls(const Controls&) = delete;
    Controls& operator=(const Controls&) = delete;

    // nullopt: the action has none.
    const std::optional<wb::InputBinding>& binding(Action a) const { return bindings_[static_cast<std::size_t>(a)]; }
    // Gives `a` the binding. An action that had it has none from now on, and is returned.
    std::optional<Action> bind(Action a, const wb::InputBinding& b);

    // After a bind that changed something.
    wb::Signal<> changed;

private:
    std::array<std::optional<wb::InputBinding>, kActionCount> bindings_;
};

}  // namespace game
