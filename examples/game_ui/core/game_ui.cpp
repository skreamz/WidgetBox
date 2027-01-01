#include "core/game_ui.hpp"

#include <algorithm>
#include <iterator>
#include <string>

#include "core/screens/chat_panel.hpp"
#include "core/screens/hud_screen.hpp"
#include "core/screens/loading_screen.hpp"
#include "core/screens/lobby_screen.hpp"
#include "core/screens/main_menu.hpp"
#include "core/screens/pause_menu.hpp"
#include "widgetbox/button_prompt.hpp"
#include "widgetbox/layout.hpp"

namespace game {

namespace {

// Every screen slides, except the pause menu, which fades in and out over the frozen HUD.
const wb::ScreenTransition kSlide{.kind = wb::ScreenTransition::Kind::Slide, .seconds = 0.3f};
const wb::ScreenTransition kFade{.kind = wb::ScreenTransition::Kind::Fade, .seconds = 0.25f};

// The bots' lines, in turn.
struct BotLine {
    const char* who;
    const char* text;
};
constexpr BotLine kBotLines[] = {
    {"Raven", "anyone seen the quest marker?"}, {"Mole", "north east, past the crates"},
    {"Raven", "terminal by the west pillar opens the gate"}, {"Kestrel", "reloading, cover me"},
    {"Mole", "two raiders circling the middle"}, {"Kestrel", "gg"},
};

}  // namespace

GameUi::GameUi(wb::Context& ctx, wb::Window& main, GameWorld& world, const GameUiOptions& opts)
    : ctx_(ctx), window_(main), world_(world), tour_(opts.tour), textures_(GameTextures::create(ctx, world)) {
    ctx.setTextureResolver(textures_.resolver());
    if (!opts.themePath.empty()) {
        theme_ = std::make_unique<wb::ThemeFile>(ctx, opts.themePath, opts.themeFile);
        ctx.setTheme(theme_->theme());
    } else if (!opts.themeText.empty()) {
        wb::ThemeFileOptions fileOptions;
        fileOptions.watch = false;
        fileOptions.onDiagnostics = opts.themeFile.onDiagnostics;
        fileOptions.read = [text = std::string(opts.themeText)](const std::string& path) -> std::optional<std::string> {
            if (path == "game_ui.wbtheme") return text;
            return std::nullopt;
        };
        theme_ = std::make_unique<wb::ThemeFile>(ctx, "game_ui.wbtheme", std::move(fileOptions));
        ctx.setTheme(theme_->theme());
    }

    addCommands();

    auto& canvas = main.root().add<wb::Canvas>();
    page_ = &canvas;
    pageGone_ = canvas.destroyed.connect([this] { page_ = nullptr; });
    stack_ = &canvas.add<wb::ScreenStack>();
    stack_->layout().anchors = {0, 0, 1, 1};
    stack_->setTransition(kSlide);
    pushedConn_ = stack_->pushed.connect([this](wb::Widget& w) { onPushed(w); });
    poppedConn_ = stack_->popped.connect([this](wb::Widget& w) { onPopped(w); });
    stack_->push<MainMenu>();
}

GameUi::~GameUi() {
    backKey_.disconnect();
    hudConns_.clear();
    pushedConn_.disconnect();
    poppedConn_.disconnect();
    if (page_) page_->remove(wb::Transition::Immediate);
    for (wb::Command* c : commands_) ctx_.commands().remove(c->id());
}

// The actions' commands, with their default pad button. Their keys are in controls_; only Pause has
// a shortcut, Escape, for when the HUD doesn't take the keys. Until a HUD exists they keep the
// application scope, where the updater keeps them disabled.
void GameUi::addCommands() {
    struct Spec {
        Action action;
        const char* id;
        wb::GamepadButton button;
    };
    const Spec specs[] = {
        {Action::Fire, "game.fire", wb::GamepadButton::RightTrigger},
        {Action::Use, "game.use", wb::GamepadButton::X},
        {Action::Chat, "game.chat", wb::GamepadButton::Y},
        {Action::Inventory, "game.inventory", wb::GamepadButton::Back},
        {Action::Pause, "game.pause", wb::GamepadButton::Start},
    };
    for (const Spec& spec : specs) {
        wb::Command& c = ctx_.commands().add(spec.id, actionName(spec.action));
        c.setGamepadButton(spec.button);
        c.setUpdater([this, a = spec.action](wb::Command& self) { self.setEnabled(actionApplies(a)); });
        commands_[static_cast<std::size_t>(spec.action)] = &c;
    }
    command(Action::Pause).setShortcut(wb::Shortcut{wb::Key::Escape}).onTriggered([this] { openPause(); });
    command(Action::Inventory).onTriggered([this] { openInventory(); });
    command(Action::Chat).onTriggered([this] {
        hud_->releaseInput();
        hud_->chat().open();
    });
    command(Action::Fire).onTriggered([this] { firePulse_ = kFirePulseSeconds; });
    command(Action::Use).onTriggered([this] {
        hud_->releaseInput();
        hud_->terminal().enterFocus();
    });
}

bool GameUi::actionApplies(Action a) const {
    switch (a) {
        case Action::Pause:
        case Action::Inventory: return top() == ScreenId::Hud;
        case Action::Fire:
        case Action::Chat: return gameInputActive();
        case Action::Use: return gameInputActive() && hud_->nearTerminal();
        default: return false;  // no command
    }
    return false;
}

bool GameUi::runAction(Action a) {
    wb::Command& c = command(a);
    c.update();
    return c.trigger();
}

void GameUi::onPushed(wb::Widget& screen) {
    if (auto* m = dynamic_cast<MainMenu*>(&screen)) {
        main_ = m;
        m->play().onClick([this] { play(); });
        m->lobby().onClick([this] { openLobby(); });
        m->settings().onClick([this] { openSettings(); });
        m->quit().onClick([this] {
            finished_ = true;
            exitCode_ = 0;
        });
    } else if (auto* l = dynamic_cast<LobbyScreen*>(&screen)) {
        lobby_ = l;
        l->joined.connect([this](const ServerRow& row) { startLoading(row.name); });
        l->back().onClick([this] { stack_->pop(); });
    } else if (auto* s = dynamic_cast<SettingsScreen*>(&screen)) {
        settings_ = s;
    } else if (auto* g = dynamic_cast<LoadingScreen*>(&screen)) {
        loading_ = g;
    } else if (auto* h = dynamic_cast<HudScreen*>(&screen)) {
        hud_ = h;
        bindHud(*h);
    } else if (auto* p = dynamic_cast<PauseMenu*>(&screen)) {
        pause_ = p;
        p->resume().onClick([this] { resume(); });
        p->inventory().onClick([this] { openInventory(); });
        p->settings().onClick([this] { openSettings(); });
        p->quitToMenu().onClick([this] { quitToMenu(); });
    } else if (auto* inv = dynamic_cast<InventoryScreen*>(&screen)) {
        inventory_ = inv;
    }
    stack_->setBackPops(backPops());
    syncModal();
    noteTop();
}

// The commands move to the HUD's scope: they fire while it is the modal with nothing focused, or
// while the focus is inside it (the chat's field). The touch Fire button runs the fire command,
// and the prompt bar shows each action's pad button or key, so a rebound one shows there at once.
void GameUi::bindHud(HudScreen& screen) {
    screen.setInputGate([this] { return gameInputActive(); });
    screen.setControls(controls_, [this](Action a) { return runAction(a); });
    const wb::ShortcutScope scope = wb::ShortcutScope::of(screen);
    for (wb::Command* c : commands_) c->setScope(scope);
    backKey_ = ctx_.commands().bindKey(wb::Shortcut{wb::Key::Back}, scope, [this] { return runAction(Action::Pause); });
    screen.fireButton().pressed.connect([this] { runAction(Action::Fire); });
    for (Action a : {Action::Pause, Action::Inventory, Action::Chat, Action::Use}) {
        wb::Command& c = command(a);
        auto& prompt = screen.prompts().add<wb::ButtonPrompt>(wb::GamepadButton::A, c.plainLabel());
        const auto show = [this, a, &c, &prompt] { prompt.setButton(c.gamepadButton()).setBinding(controls_.binding(a)); };
        show();
        hudConns_.emplace_back(c.changed.connect(show));
        hudConns_.emplace_back(controls_.changed.connect(show));
    }
    // A key that is another action's now would never let go of the one it holds.
    hudConns_.emplace_back(controls_.changed.connect([&screen] { screen.releaseInput(); }));
}

void GameUi::syncModal() {
    if (!hud_) return;
    const bool want = top() == ScreenId::Hud;
    const bool on = window_.modal() == hud_;
    if (want && !on && hud_->window() == &window_) window_.pushModal(*hud_);
    else if (!want && on) window_.popModal(*hud_);
}

void GameUi::leaveHud() {
    if (!hud_) return;
    hud_->chat().close();
    if (hud_->terminal().hasFocus()) hud_->terminal().leaveFocus();
    hud_->terminal().cancelPointers();
    terminalPress_.reset();
    hud_->releaseInput();
    firePulse_ = 0;
    if (window_.modal() == hud_) window_.popModal(*hud_);
}

void GameUi::onPopped(wb::Widget& screen) {
    const wb::Widget* gone = &screen;
    if (gone == static_cast<wb::Widget*>(lobby_)) lobby_ = nullptr;
    if (gone == static_cast<wb::Widget*>(settings_)) settings_ = nullptr;
    if (gone == static_cast<wb::Widget*>(loading_)) loading_ = nullptr;
    if (gone == static_cast<wb::Widget*>(hud_)) {
        backKey_.disconnect();
        hudConns_.clear();
        if (window_.modal() == hud_) window_.popModal(*hud_);
        hud_ = nullptr;
    }
    if (gone == static_cast<wb::Widget*>(pause_)) pause_ = nullptr;
    if (gone == static_cast<wb::Widget*>(inventory_)) inventory_ = nullptr;
    if (gone == static_cast<wb::Widget*>(main_)) main_ = nullptr;
    stack_->setBackPops(backPops());
    syncModal();
    noteTop();
}

// Back pops, except from the HUD (Escape and Start open the pause menu there) and while loading.
bool GameUi::backPops() const {
    const ScreenId id = top();
    return id != ScreenId::Hud && id != ScreenId::Loading;
}

void GameUi::noteTop() {
    const ScreenId id = top();
    if (id == lastTop_) return;
    lastTop_ = id;
    screenChanged.emit(id);
}

ScreenId GameUi::top() const {
    const wb::Widget* t = stack_ ? stack_->top() : nullptr;
    if (t == static_cast<wb::Widget*>(lobby_)) return ScreenId::Lobby;
    if (t == static_cast<wb::Widget*>(settings_)) return ScreenId::Settings;
    if (t == static_cast<wb::Widget*>(loading_)) return ScreenId::Loading;
    if (t == static_cast<wb::Widget*>(hud_)) return ScreenId::Hud;
    if (t == static_cast<wb::Widget*>(pause_)) return ScreenId::Pause;
    if (t == static_cast<wb::Widget*>(inventory_)) return ScreenId::Inventory;
    if (t == static_cast<wb::Widget*>(main_) || !main_) return ScreenId::MainMenu;
    // A screen onPushed has not met yet: a replace's new top while `popped` runs for the old one.
    return lastTop_;
}

bool GameUi::gameInputActive() const {
    return top() == ScreenId::Hud && hud_ && !hud_->chat().isOpen() && !hud_->terminal().hasFocus();
}

std::span<const wb::ThemeDiagnostic> GameUi::themeDiagnostics() const {
    if (!theme_) return {};
    return theme_->diagnostics();
}

ChatPanel* GameUi::chat() { return hud_ ? &hud_->chat() : nullptr; }

wb::Window* GameUi::terminalWindow() { return hud_ ? &hud_->terminal().window() : nullptr; }

bool GameUi::routeTerminalPointer(std::optional<wb::Vec2> uv, bool down, bool up,
                                  std::optional<wb::Vec2> windowPoint, TerminalPointer pointer) {
    if (!hud_ || top() != ScreenId::Hud) return false;
    if (windowPoint && hud_->controlAt(*windowPoint, pointer.finger ? wb::PointerType::Touch : wb::PointerType::Mouse))
        uv = std::nullopt;
    wb::WorldScreen& term = hud_->terminal();
    const bool holder = terminalPress_ == pointer;
    // While the terminal holds one pointer's press, every other pointer is the main window's.
    if (terminalPress_ && !holder) return false;
    if (up) {
        // A release of a press the terminal did not take is the main window's, over the quad or not.
        if (!holder) return false;
        // A release off the terminal still ends the press it took.
        term.pointerMove(uv);
        term.pointerUp();
        terminalPress_.reset();
        return true;
    }
    if (down) {
        term.pointerMove(uv);
        if (!uv) return false;
        term.pointerDown();
        terminalPress_ = pointer;
        if (!term.hasFocus()) {
            hud_->chat().close();
            hud_->releaseInput();
            term.enterFocus();
        }
        return true;
    }
    // A motion: the held press's drag is the terminal's; otherwise the mouse hovers the terminal
    // (a finger has no hover) and the main window still sees the motion.
    if (holder) {
        term.pointerMove(uv);
        return true;
    }
    if (!pointer.finger) term.pointerMove(uv);
    return false;
}

void GameUi::update(float dt) {
    dt = std::clamp(dt, 0.f, GameWorld::kMaxDt);
    if (top() == ScreenId::Loading && loading_) {
        loadSeconds_ += dt;
        loading_->setProgress(loadSeconds_ / kLoadingSeconds);
        // The HUD takes the loading screen's place, so a quit to the menu finds no loading
        // screen under it.
        if (loadSeconds_ >= kLoadingSeconds) stack_->replace<HudScreen>(ctx_, world_, textures_);
    }
    if (top() != ScreenId::Hud || !hud_) {
        input_ = {};
        return;
    }
    // In game: the world runs; it reads the input only while the HUD owns it.
    PlayerInput in{};
    if (gameInputActive()) {
        // A zero-length frame runs nothing in the world: it must not take the camera's look.
        if (dt > 0) in = hud_->heldInput();
        if (firePulse_ > 0) in.fire = true;
    } else {
        hud_->releaseInput();
    }
    firePulse_ = std::max(0.f, firePulse_ - dt);
    input_ = in;
    const int rounds = world_.ammo();
    world_.update(dt, input_);
    // A shot fired from a pad rumbles it a little. Under the mouse, touch or with no pad there
    // is nothing to rumble (and rumble() just answers false without a platform).
    const wb::InputFamily family = ctx_.inputFamily();
    const std::optional<int> pad = ctx_.activeGamepad();
    if (world_.ammo() < rounds && pad && family != wb::InputFamily::KeyboardMouse && family != wb::InputFamily::Touch)
        ctx_.rumble(*pad, kShotRumbleLow, kShotRumbleHigh, kShotRumbleSeconds);
    hud_->sync(dt);
    hud_->chat().update(dt);
    postBots(dt);
}

void GameUi::postBots(float dt) {
    botClock_ += dt;
    while (botClock_ >= kBotSeconds) {
        botClock_ -= kBotSeconds;
        const BotLine& line = kBotLines[botLine_];
        botLine_ = (botLine_ + 1) % std::size(kBotLines);
        hud_->chat().post(line.who, line.text);
    }
}

void GameUi::startLoading(std::string_view subject) {
    if (top() != ScreenId::MainMenu && top() != ScreenId::Lobby) return;
    loadSeconds_ = 0;
    auto& screen = stack_->push<LoadingScreen>();
    screen.setSubject(std::string(subject));
}

void GameUi::play() {
    if (top() == ScreenId::MainMenu) startLoading("Entering the arena");
}

void GameUi::openLobby() {
    if (top() != ScreenId::MainMenu) return;
    stack_->push<LobbyScreen>(lobbyModel_);
}

void GameUi::openSettings() {
    if (top() != ScreenId::MainMenu && top() != ScreenId::Pause) return;
    stack_->push<SettingsScreen>(ctx_, window_, uiSettings_, std::span<wb::Command* const>(commands_), controls_);
}

void GameUi::openPause() {
    if (top() != ScreenId::Hud) return;
    leaveHud();
    // Translucent and pausing: the HUD stays painted under the menu's scrim, frozen (its time
    // scale 0) until the menu leaves.
    stack_->pushWith<PauseMenu>(
        wb::ScreenOptions{.coversBelow = false, .enter = kFade, .exit = kFade, .pauseBelow = true});
}

void GameUi::openInventory() {
    if (top() != ScreenId::Hud && top() != ScreenId::Pause) return;
    leaveHud();
    stack_->push<InventoryScreen>(items_, textures_);
}

void GameUi::resume() {
    if (top() != ScreenId::Pause) return;
    stack_->pop();
}

void GameUi::quitToMenu() {
    if (top() == ScreenId::MainMenu || !main_) return;
    leaveHud();
    world_.reset();
    items_.reset();
    loadSeconds_ = 0;
    botClock_ = 0;
    botLine_ = 0;
    input_ = {};
    stack_->popTo(*main_);
}

}  // namespace game
