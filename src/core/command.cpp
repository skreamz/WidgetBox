// Commands, raw key bindings and the shortcut matching that Window::routeShortcut drives.
#include "widgetbox/command.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "command_window.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

namespace detail {

// One registered binding: a raw handler or a command's shortcut. Owned by the registry's
// entries_; routing holds extra references while it runs, so a handler may disconnect it.
struct BindingEntry {
    Shortcut shortcut;                  // key bindings
    std::optional<GamepadButton> button;  // gamepad bindings (then `shortcut` is unused)
    ShortcutScope scope;
    bool fallback = false;
    bool dead = false;          // disconnected, erased, or its scope died
    std::uint64_t seq = 0;      // registration order
    std::function<bool()> handler;  // raw bindings
    std::weak_ptr<Command> command; // command bindings
    CommandRegistry* registry = nullptr;  // null once erased or the registry is gone
    ScopedConnection scopeGone;
};

}  // namespace detail

namespace {

// The widget, or the window's root, whose destroyed signal ends the scope; null for the
// application scope or a scope that is already dead.
Widget* scopeOwner(const ShortcutScope& s) {
    switch (s.kind) {
    case ShortcutScope::Kind::Window: return s.window ? &s.window->root() : nullptr;
    case ShortcutScope::Kind::Widget: return s.widget;
    case ShortcutScope::Kind::Application: return nullptr;
    }
    return nullptr;
}

bool scopeDead(const ShortcutScope& s) {
    return s.kind != ShortcutScope::Kind::Application && !scopeOwner(s);
}

bool isFunctionKey(Key k) {
    return (k >= Key::F1 && k <= Key::F12) || (k >= Key::F13 && k <= Key::F24);
}

// Text-input mode: whether s carries a command modifier (Primary resolved). Ctrl+Alt without
// Super is AltGr, which types text, so it counts as none. On Apple, Option (Alt) without Cmd or
// Ctrl types text too (Option+E starts an accent), so it also counts as none.
bool matchesInText(const Shortcut& s, bool apple) {
    if (isFunctionKey(s.key)) return true;
    const bool ctrl = s.ctrl || (s.primary && !apple);
    const bool super = s.super || (s.primary && apple);
    if (ctrl && s.alt && !super) return false;
    if (apple && s.alt && !ctrl && !super) return false;
    return ctrl || s.alt || super;
}

}  // namespace

void CommandRegistry::validate(const ShortcutScope& s, const char* who) {
    if (s.kind != ShortcutScope::Kind::Widget || !s.widget) return;
    if (!s.widget->window())
        throw std::logic_error(std::string(who) + ": the scope widget must be in a window");
    // A dying widget's destroyed has fired or is firing: a binding connected now would never
    // learn of its death. A child's destroyed handler still reaches its dying parent here.
    for (const Widget* w = s.widget; w; w = w->parent_)
        if (w->dying_)
            throw std::logic_error(std::string(who) + ": the scope widget is being destroyed");
}

// ---- KeyBinding ----

KeyBinding::KeyBinding(KeyBinding&& o) noexcept : entry_(std::exchange(o.entry_, {})) {}

KeyBinding& KeyBinding::operator=(KeyBinding&& o) noexcept {
    if (this != &o) {
        disconnect();
        entry_ = std::exchange(o.entry_, {});
    }
    return *this;
}

void KeyBinding::disconnect() {
    if (auto e = entry_.lock()) {
        e->dead = true;
        if (e->registry) e->registry->erase(e.get());
    }
    entry_.reset();
}

bool KeyBinding::active() const {
    auto e = entry_.lock();
    return e && !e->dead;
}

// ---- Command ----

Command::Command(Key_, CommandRegistry& r, std::string id, std::string label)
    : id_(std::move(id)), label_(std::move(label)), registry_(&r) {}

Command::~Command() = default;

Command& Command::setLabel(std::string label) {
    if (label == label_) return *this;
    label_ = std::move(label);
    changed.emit();
    return *this;
}

std::string Command::plainLabel() const {
    std::string out;
    out.reserve(label_.size());
    for (std::size_t i = 0; i < label_.size(); ++i) {
        if (label_[i] != '&') {
            out += label_[i];
        } else if (i + 1 < label_.size() && label_[i + 1] == '&') {
            out += '&';
            ++i;
        }
    }
    return out;
}

Command& Command::setShortcut(std::optional<Shortcut> s) {
    if (s == shortcut_) return *this;
    shortcut_ = s;
    rebind();
    changed.emit();
    return *this;
}

Command& Command::setScope(ShortcutScope s) {
    CommandRegistry::validate(s, "wb::Command::setScope");
    if (s == scope_) return *this;
    scope_ = s;
    watchScope();
    rebind();
    changed.emit();
    return *this;
}

void Command::watchScope() {
    scopeGone_ = {};
    if (Widget* owner = scopeOwner(scope_)) {
        scopeGone_ = owner->destroyed.connect([this] {
            // The kind is kept; the binding's own entry goes inert through its connection.
            scope_.widget = nullptr;
            scope_.window = nullptr;
            scopeGone_.disconnect();
        });
    }
}

void Command::rebind() {
    binding_.disconnect();
    buttonBinding_.disconnect();
    if (!registry_ || scopeDead(scope_)) return;
    if (shortcut_) {
        auto e = registry_->addEntry(*shortcut_, scope_, KeyBinding::Normal);
        e->command = weak_from_this();
        binding_ = KeyBinding(e);
    }
    if (button_) {
        auto e = registry_->addButtonEntry(*button_, scope_, KeyBinding::Normal);
        e->command = weak_from_this();
        buttonBinding_ = KeyBinding(e);
    }
}

Command& Command::setGamepadButton(std::optional<GamepadButton> b) {
    if (b == button_) return *this;
    button_ = b;
    rebind();
    changed.emit();
    return *this;
}

Command& Command::setEnabled(bool on) {
    if (on == enabled_) return *this;
    enabled_ = on;
    changed.emit();
    return *this;
}

Command& Command::setCheckable(bool on) {
    if (on == checkable_) return *this;
    checkable_ = on;
    changed.emit();
    return *this;
}

Command& Command::setChecked(bool on) {
    if (on == checked_) return *this;
    checked_ = on;
    // Keep the command alive across the other members' changed handlers.
    auto self = weak_from_this().lock();
    if (on && !group_.empty() && registry_) registry_->groupChecked(*this);
    changed.emit();
    return *this;
}

Command& Command::setGroup(std::string group) {
    if (group == group_) return *this;
    group_ = std::move(group);
    if (!group_.empty()) checkable_ = true;
    auto self = weak_from_this().lock();
    if (checked_ && !group_.empty() && registry_) registry_->groupChecked(*this);
    changed.emit();
    return *this;
}

Command& Command::setIcon(std::optional<Icon> icon) {
    if (icon == icon_) return *this;
    icon_ = icon;
    changed.emit();
    return *this;
}

Command& Command::setAutoRepeat(bool on) {
    if (on == autoRepeat_) return *this;
    autoRepeat_ = on;
    changed.emit();
    return *this;
}

Command& Command::setUpdater(std::function<void(Command&)> fn) {
    updater_ = std::move(fn);
    return *this;
}

void Command::update() {
    if (!updater_) return;
    auto self = weak_from_this().lock();
    auto fn = updater_;  // the updater may replace itself
    fn(*this);
}

bool Command::trigger() {
    if (!enabled_) return false;
    auto self = weak_from_this().lock();
    if (!group_.empty()) setChecked(true);
    else if (checkable_) setChecked(!checked_);
    triggered.emit();
    return true;
}

Command& Command::onTriggered(std::function<void()> fn) {
    triggered.connect(std::move(fn));
    return *this;
}

// ---- CommandRegistry ----

CommandRegistry::~CommandRegistry() {
    for (auto& e : entries_) {
        e->dead = true;
        e->registry = nullptr;
    }
    for (auto& c : commands_) c->registry_ = nullptr;
}

Command& CommandRegistry::add(std::string id, std::string label, std::optional<Shortcut> shortcut) {
    if (find(id)) throw std::logic_error("wb::CommandRegistry::add: duplicate command id \"" + id + "\"");
    auto c = std::make_shared<Command>(Command::Key_{}, *this, std::move(id), std::move(label));
    commands_.push_back(c);
    c->shortcut_ = shortcut;
    c->rebind();
    return *c;
}

Command* CommandRegistry::find(std::string_view id) const {
    for (const auto& c : commands_)
        if (c->id_ == id) return c.get();
    return nullptr;
}

bool CommandRegistry::remove(std::string_view id) {
    auto it = std::find_if(commands_.begin(), commands_.end(),
                           [&](const std::shared_ptr<Command>& c) { return c->id_ == id; });
    if (it == commands_.end()) return false;
    std::shared_ptr<Command> c = std::move(*it);
    commands_.erase(it);
    c->binding_.disconnect();
    c->buttonBinding_.disconnect();
    c->registry_ = nullptr;
    c->removed.emit();
    return true;
}

std::vector<Command*> CommandRegistry::commands() const {
    std::vector<Command*> out;
    out.reserve(commands_.size());
    for (const auto& c : commands_) out.push_back(c.get());
    return out;
}

std::vector<Command*> CommandRegistry::commandsFor(const Shortcut& s) const {
    std::vector<Command*> out;
    for (const auto& c : commands_)
        if (c->shortcut_ == s) out.push_back(c.get());
    return out;
}

std::vector<Command*> CommandRegistry::commandsForButton(GamepadButton b) const {
    std::vector<Command*> out;
    for (const auto& c : commands_)
        if (c->button_ == b) out.push_back(c.get());
    return out;
}

KeyBinding CommandRegistry::bindButton(GamepadButton b, ShortcutScope scope, std::function<bool()> handler,
                                       KeyBinding::Priority p) {
    validate(scope, "wb::CommandRegistry::bindButton");
    if (!handler || scopeDead(scope)) return {};
    auto e = addButtonEntry(b, scope, p);
    e->handler = std::move(handler);
    return KeyBinding(e);
}

KeyBinding CommandRegistry::bindKey(Shortcut s, ShortcutScope scope, std::function<bool()> handler,
                                    KeyBinding::Priority p) {
    validate(scope, "wb::CommandRegistry::bindKey");
    if (!handler || scopeDead(scope)) return {};
    auto e = addEntry(s, scope, p);
    e->handler = std::move(handler);
    return KeyBinding(e);
}

std::shared_ptr<detail::BindingEntry> CommandRegistry::addEntry(const Shortcut& s, const ShortcutScope& scope,
                                                                KeyBinding::Priority p) {
    // Erased entries leave entries_ at once, so it holds only live bindings and scope deaths.
    auto e = std::make_shared<detail::BindingEntry>();
    e->shortcut = s;
    e->scope = scope;
    e->fallback = p == KeyBinding::Fallback;
    e->seq = nextSeq_++;
    e->registry = this;
    entries_.push_back(e);
    if (Widget* owner = scopeOwner(scope)) {
        detail::BindingEntry* raw = e.get();
        e->scopeGone = owner->destroyed.connect([raw] {
            // Runs inside the owner's teardown: the entry goes inert and leaves the registry.
            // The emit keeps this lambda alive; nothing touches `raw` after erase.
            raw->dead = true;
            raw->scope.widget = nullptr;
            raw->scope.window = nullptr;
            if (raw->registry) raw->registry->erase(raw);
        });
    }
    return e;
}

std::shared_ptr<detail::BindingEntry> CommandRegistry::addButtonEntry(GamepadButton b, const ShortcutScope& scope,
                                                                      KeyBinding::Priority p) {
    auto e = addEntry(Shortcut{}, scope, p);
    e->button = b;
    return e;
}

void CommandRegistry::erase(const detail::BindingEntry* e) {
    auto it = std::find_if(entries_.begin(), entries_.end(),
                           [e](const std::shared_ptr<detail::BindingEntry>& p) { return p.get() == e; });
    if (it == entries_.end()) return;
    // Move it out first: destroying the entry runs ScopedConnection and handler destructors,
    // which must not see entries_ mid-erase.
    std::shared_ptr<detail::BindingEntry> keep = std::move(*it);
    entries_.erase(it);
    keep->registry = nullptr;
}

void CommandRegistry::groupChecked(Command& c) {
    // Snapshot: a changed handler may add or remove commands.
    std::vector<std::shared_ptr<Command>> group;
    for (const auto& o : commands_)
        if (o.get() != &c && o->group_ == c.group_ && o->checked_) group.push_back(o);
    for (auto& o : group)
        if (o->registry_ == this && o->group_ == c.group_) o->setChecked(false);
}

bool CommandRegistry::route(Window& win, std::span<const Widget* const> chain, bool textInput,
                            const KeyEvent& k, bool apple, bool widgetScopesOnly) {
    return routeWith(win, chain, k.repeat, widgetScopesOnly, [&](const detail::BindingEntry& e) {
        if (e.button || !e.shortcut.matches(k, apple)) return false;
        return !textInput || matchesInText(e.shortcut, apple);
    });
}

bool CommandRegistry::routeButton(Window& win, std::span<const Widget* const> chain, const GamepadEvent& g,
                                  bool widgetScopesOnly) {
    return routeWith(win, chain, g.repeat, widgetScopesOnly,
                     [&](const detail::BindingEntry& e) { return e.button == g.button; });
}

template <class Match>
bool CommandRegistry::routeWith(Window& win, std::span<const Widget* const> chain, bool repeat,
                                bool widgetScopesOnly, Match&& matches) {
    struct Candidate {
        std::shared_ptr<detail::BindingEntry> entry;
        int pass;   // 0 Normal, 1 Fallback
        std::size_t level;  // chain index, then window, then application
    };
    // Empty until an entry matches, so an input no binding wants allocates nothing.
    std::vector<Candidate> found;
    for (const auto& e : entries_) {
        if (e->dead || !matches(*e)) continue;
        if (widgetScopesOnly && e->scope.kind != ShortcutScope::Kind::Widget) continue;
        std::size_t level = 0;
        switch (e->scope.kind) {
        case ShortcutScope::Kind::Widget: {
            auto it = std::find(chain.begin(), chain.end(), e->scope.widget);
            if (!e->scope.widget || it == chain.end()) continue;
            level = static_cast<std::size_t>(it - chain.begin());
            break;
        }
        case ShortcutScope::Kind::Window:
            if (e->scope.window != &win) continue;
            level = chain.size();
            break;
        case ShortcutScope::Kind::Application: level = chain.size() + 1; break;
        }
        found.push_back({e, e->fallback ? 1 : 0, level});
    }
    std::sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) {
        return std::tuple(a.pass, a.level, b.entry->seq) < std::tuple(b.pass, b.level, a.entry->seq);
    });
    if (found.empty()) return false;
    const detail::CommandWindowScope from(&win.context(), &win);
    for (const Candidate& c : found) {
        // An earlier handler may have disconnected it, or its command's updater re-bound it.
        if (c.entry->dead) continue;
        if (c.entry->handler) {
            if (c.entry->handler()) return true;
            continue;
        }
        // Held across update() and trigger(): either may remove the command.
        std::shared_ptr<Command> cmd = c.entry->command.lock();
        if (!cmd) continue;
        cmd->update();
        if (c.entry->dead || !cmd->enabled()) continue;
        if (repeat && !cmd->autoRepeat()) return true;
        cmd->trigger();
        return true;
    }
    return false;
}

}  // namespace wb
