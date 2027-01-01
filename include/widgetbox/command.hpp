#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/draw.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/signal.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class Window;
class Widget;
class Command;
class CommandRegistry;

namespace detail {
struct BindingEntry;
struct UndoBindingAccess;
}

/// An image for a command (menus, toolbars). A monochrome icon is drawn tinted with the
/// widget's foreground colour; otherwise it is drawn as is. A picture looks the same in both layout
/// directions, unless `mirrored` is set.
struct Icon {
    TextureId texture{TextureId::Invalid};
    Size size{16, 16};
    Rect uv{0, 0, 1, 1};
    bool monochrome = true;
    /// Turned round left to right in a right-to-left layout: for a picture that points, such as "back".
    bool mirrored = false;
    friend bool operator==(const Icon&, const Icon&) = default;
};

/// Where a key binding applies.
/// - Application: any window of the Context.
/// - Window: only key events routed to that window.
/// - Widget: only while focus is that widget or inside it. "Inside" follows the parents and
///   continues through a Popup's anchor (as Widget::theme() does), so a panel's shortcut still
///   works while a dropdown list opened from it has focus.
/// Binding to a widget that is not in a window, or that is being destroyed (bindKey,
/// Command::setScope), throws std::logic_error. When a scope widget or window is destroyed, its
/// bindings become inert (they never fire again) and a command's scope() keeps its kind with the
/// pointer reading null.
struct ShortcutScope {
    enum class Kind { Application, Window, Widget };
    Kind kind = Kind::Application;
    Window* window = nullptr;
    Widget* widget = nullptr;

    static ShortcutScope application() { return {}; }
    static ShortcutScope of(Window& w) { return {Kind::Window, &w, nullptr}; }
    static ShortcutScope of(Widget& w) { return {Kind::Widget, nullptr, &w}; }

    friend bool operator==(const ShortcutScope&, const ShortcutScope&) = default;
};

/// A registered raw key binding (CommandRegistry::bindKey). Move-only RAII: destroying it or
/// calling disconnect() unregisters the binding. It holds a weak handle, like Connection, so
/// disconnect() or destruction after the registry (its Context) is gone is a no-op. A
/// default-constructed KeyBinding is inactive. What a game's player binds and the app saves is an
/// InputBinding (input_binding.hpp), a value that registers nothing.
class KeyBinding {
public:
    /// Fallback bindings are tried after every Normal binding at every scope level.
    enum Priority { Normal, Fallback };

    KeyBinding() = default;
    KeyBinding(const KeyBinding&) = delete;
    KeyBinding& operator=(const KeyBinding&) = delete;
    KeyBinding(KeyBinding&& o) noexcept;
    KeyBinding& operator=(KeyBinding&& o) noexcept;
    ~KeyBinding() { disconnect(); }

    void disconnect();
    /// False once disconnected, after the registry is gone, or once its scope died.
    bool active() const;

private:
    friend class CommandRegistry;
    friend class Command;
    explicit KeyBinding(std::weak_ptr<detail::BindingEntry> e) : entry_(std::move(e)) {}
    std::weak_ptr<detail::BindingEntry> entry_;
};

/// An action with a label, an optional shortcut and state that menus, toolbars and shortcuts
/// share. Created and owned by a CommandRegistry (Context::commands()). Setters return *this
/// and emit `changed` once when the value changed.
///
/// Label markup: '&' marks the next character as the mnemonic and "&&" is a literal '&'.
/// plainLabel() strips the marks; anything that shows a label without mnemonics (tooltips) uses
/// it.
///
/// The shortcut is a Normal binding the command owns, in its scope(). Setting the shortcut or
/// the scope re-registers it, which makes it the most recently registered binding.
class Command : public std::enable_shared_from_this<Command> {
    struct Key_ {
        explicit Key_() = default;
    };

public:
    /// Use CommandRegistry::add.
    Command(Key_, CommandRegistry& r, std::string id, std::string label);
    Command(const Command&) = delete;
    Command& operator=(const Command&) = delete;
    ~Command();

    const std::string& id() const { return id_; }
    const std::string& label() const { return label_; }
    Command& setLabel(std::string label);
    std::string plainLabel() const;

    const std::optional<Shortcut>& shortcut() const { return shortcut_; }
    Command& setShortcut(std::optional<Shortcut> s);
    /// A gamepad button that triggers the command, in scope() like the shortcut (see
    /// CommandRegistry for the routing). A trigger counts as a button (LeftTrigger,
    /// RightTrigger).
    const std::optional<GamepadButton>& gamepadButton() const { return button_; }
    Command& setGamepadButton(std::optional<GamepadButton> b);
    const ShortcutScope& scope() const { return scope_; }
    /// Throws std::logic_error for a Widget scope whose widget is not in a window or is being
    /// destroyed (the command is unchanged then).
    Command& setScope(ShortcutScope s);

    bool enabled() const { return enabled_; }
    Command& setEnabled(bool on);
    bool checkable() const { return checkable_; }
    Command& setCheckable(bool on);
    bool checked() const { return checked_; }
    /// Checking a command with a group unchecks the other commands of that group.
    Command& setChecked(bool on);
    const std::string& group() const { return group_; }
    /// A radio group. A non-empty group makes the command checkable.
    Command& setGroup(std::string group);

    const std::optional<Icon>& icon() const { return icon_; }
    Command& setIcon(std::optional<Icon> icon);
    /// Whether a held key's repeats trigger it (default false: a repeat is consumed, not
    /// triggered).
    Command& setAutoRepeat(bool on);
    bool autoRepeat() const { return autoRepeat_; }

    /// The updater refreshes enabled, checked, label and so on just before the command is used:
    /// update() runs it, and shortcut routing, menus and toolbars call update(). It may remove
    /// the command. Setting it emits nothing. Context::commandWindow() says which window the command
    /// is about to be used from. An open menu asks its commands again once it has the focus: an
    /// updater runs two or three times for each opening, and once more for the item that is chosen. So
    /// one that asks a widget's hasFocus() turns its item off: ask Window::canPerformEdit, which finds
    /// the text the user came from.
    Command& setUpdater(std::function<void(Command&)> fn);
    void update();

    /// False when disabled. Otherwise: a command with a group checks itself (a checked one stays
    /// checked), a checkable one toggles, then `triggered` fires and it returns true. The command
    /// stays alive until trigger() returns, so a handler may remove it.
    bool trigger();

    /// A handler of triggered finds the window it was used from in Context::commandWindow().
    Signal<> triggered, changed;
    /// Fires when the command is removed from its registry, after find() stops returning it.
    Signal<> removed;
    /// Connects fn to triggered for the command's lifetime.
    Command& onTriggered(std::function<void()> fn);

private:
    friend class CommandRegistry;
    /// @cond WB_INTERNAL
    friend struct detail::UndoBindingAccess;
    /// @endcond
    void rebind();
    void watchScope();

    std::string id_, label_;
    std::optional<Shortcut> shortcut_;
    std::optional<GamepadButton> button_;
    ShortcutScope scope_;
    bool enabled_ = true, checkable_ = false, checked_ = false, autoRepeat_ = false;
    std::string group_;
    std::optional<Icon> icon_;
    std::function<void(Command&)> updater_;
    CommandRegistry* registry_;  ///< null once removed or the registry is gone
    KeyBinding binding_;         ///< the shortcut's binding, when there is one
    KeyBinding buttonBinding_;   ///< the gamepad button's binding, when there is one
    ScopedConnection scopeGone_; ///< the scope widget's (or window root's) destroyed
    std::weak_ptr<void> undoOwner_;  ///< the UndoBinding that drives it (bindUndoCommands)
};

/// The Context's commands and raw key bindings (Context::commands()).
///
/// Routing (Window, for every key-down that the focused widget and its ancestors declined, or
/// with nothing focused): widget scopes are skipped while the focused widget or an ancestor
/// awaits a deferred removal (as activation is). Bindings whose shortcut matches the event
/// (Shortcut::matches with Context::appleModifiers()) are tried widget-scoped from the focused
/// widget outward (innermost first), then window-scoped, then application-scoped; within one
/// level the most recently registered first. Fallback bindings come after every Normal binding,
/// in the same order among themselves. A command binding first runs the command's update() and
/// is skipped when the command is then disabled (or was removed or re-bound by the updater). A
/// raw handler returning true consumes the key; returning false tries the next binding, then
/// built-in navigation. A key repeat that reaches an enabled command is consumed, and triggers
/// it only when autoRepeat() is set. Raw handlers are also called for repeats.
///
/// Gamepad buttons (Window::routeKeyboard, for a button-down the focused widget and its ancestors
/// declined, or with nothing focused) search the same scopes in the same order: widget scopes from
/// the focused widget outward, window, application, then Fallback. Up events never trigger. A
/// command binds its button through Command::setGamepadButton (updater, disabled and repeat rules
/// as for keys: a repeat that reaches an enabled command is consumed and triggers it only with
/// autoRepeat(); bindButton handlers see repeats). The D-pad and A go to the built-in navigation
/// and activation first and reach bindings only when it did nothing; every other button reaches
/// bindings first, then the built-ins (B and Back).
///
/// Built-in keys first: Space, Enter, Tab, Shift+Tab, the arrows and Escape with no other
/// modifier go to the built-in focus handling before any binding, and reach bindings only when
/// it does not use them. Space and Enter are used whenever an enabled widget has focus (it is
/// activated; a repeat is used without activating again), Tab and Shift+Tab whenever the window
/// has a focusable widget, an arrow when spatial navigation finds a widget to move to, and
/// Escape when it closes a popup. So an application-level Space command (play/pause) fires only
/// while nothing is focused, and a plain Left binding only where navigation cannot move left.
/// Bindings with Ctrl, Alt, Super or (other than Shift+Tab) Shift come before built-in handling.
///
/// Text input wins: while the focused widget accepts text input, a binding whose modifiers
/// (Primary resolved) include none of Ctrl, Alt or Super is not matched, except on F1-F24.
/// Ctrl+Alt without Super counts as none (AltGr types text). With appleModifiers() on, Option
/// (Alt), with or without Shift, and neither Cmd nor Ctrl also counts as none: Option types
/// characters on macOS (Option+E starts an accent).
class CommandRegistry {
public:
    CommandRegistry(const CommandRegistry&) = delete;
    CommandRegistry& operator=(const CommandRegistry&) = delete;
    ~CommandRegistry();

    /// Throws std::logic_error when id is already registered.
    Command& add(std::string id, std::string label,
                 std::optional<Shortcut> shortcut = std::nullopt);
    Command* find(std::string_view id) const;
    /// Unregisters the command and its shortcut, then emits its `removed`. The command is
    /// destroyed afterwards, unless a trigger() or shortcut routing on it is still running (it
    /// lives until that returns). False when there is no such id.
    bool remove(std::string_view id);
    /// In add order.
    std::vector<Command*> commands() const;
    /// Throws std::logic_error for a Widget scope whose widget is not in a window or is being
    /// destroyed (from a destroyed handler). A Window or Widget scope with a null pointer gives
    /// an inert binding (it never fires).
    [[nodiscard]] KeyBinding bindKey(Shortcut s, ShortcutScope scope, std::function<bool()> handler,
                                     KeyBinding::Priority p = KeyBinding::Normal);
    /// The commands whose shortcut() equals s, in add order.
    std::vector<Command*> commandsFor(const Shortcut& s) const;
    /// A raw handler for a gamepad button-down (see the routing above). Same scope rules as
    /// bindKey.
    [[nodiscard]] KeyBinding bindButton(GamepadButton b, ShortcutScope scope, std::function<bool()> handler,
                                        KeyBinding::Priority p = KeyBinding::Normal);
    /// The commands whose gamepadButton() is b, in add order.
    std::vector<Command*> commandsForButton(GamepadButton b) const;

private:
    friend class Command;
    friend class KeyBinding;
    friend class Window;
    friend class Context;  // the only owner: routing reaches no other registry
    CommandRegistry() = default;

    /// Throws std::logic_error for a Widget scope whose widget is not in a window or is being
    /// destroyed (it or an ancestor is in its destroyed phase).
    static void validate(const ShortcutScope& s, const char* who);

    /// The scope must already be validated.
    std::shared_ptr<detail::BindingEntry> addEntry(const Shortcut& s, const ShortcutScope& scope,
                                                   KeyBinding::Priority p);
    std::shared_ptr<detail::BindingEntry> addButtonEntry(GamepadButton b, const ShortcutScope& scope,
                                                         KeyBinding::Priority p);
    void erase(const detail::BindingEntry* e);
    void groupChecked(Command& c);
    /// Window::routeShortcut: `chain` is the focused widget and its scope ancestors, innermost
    /// first (empty with nothing focused). `widgetScopesOnly` (a modal is set) skips window and
    /// application bindings.
    bool route(Window& win, std::span<const Widget* const> chain, bool textInput,
               const KeyEvent& k, bool apple, bool widgetScopesOnly = false);
    /// The same for a gamepad button-down.
    bool routeButton(Window& win, std::span<const Widget* const> chain, const GamepadEvent& g,
                     bool widgetScopesOnly = false);
    /// Shared search: `matches` says whether an entry applies to the event.
    template <class Match>
    bool routeWith(Window& win, std::span<const Widget* const> chain, bool repeat,
                   bool widgetScopesOnly, Match&& matches);

    std::vector<std::shared_ptr<Command>> commands_;
    std::vector<std::shared_ptr<detail::BindingEntry>> entries_;
    std::uint64_t nextSeq_ = 1;
};

/// @}

}  // namespace wb
