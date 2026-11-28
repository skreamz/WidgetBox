#include "core/game_ui.hpp"

#include <algorithm>
#include <string>

#include "core/screens/hud_screen.hpp"
#include "core/screens/loading_screen.hpp"
#include "core/screens/lobby_screen.hpp"
#include "core/screens/main_menu.hpp"
#include "core/screens/pause_menu.hpp"
#include "widgetbox/layout.hpp"

namespace game {

namespace {

const wb::ScreenTransition kSlide{.kind = wb::ScreenTransition::Kind::Slide, .seconds = 0.3f};
const wb::ScreenTransition kFade{.kind = wb::ScreenTransition::Kind::Fade, .seconds = 0.25f};

}  // namespace

GameUi::GameUi(wb::Context& ctx, wb::Window& main, GameWorld& world, const GameUiOptions& opts)
    : ctx_(ctx), window_(main), world_(world), tour_(opts.tour), textures_(GameTextures::create(ctx, world)) {
    ctx.setTextureResolver(textures_.resolver());
    if (!opts.themeText.empty()) {
        wb::ThemeFileOptions fileOptions;
        fileOptions.watch = false;
        fileOptions.read = [text = std::string(opts.themeText)](const std::string& path) -> std::optional<std::string> {
            if (path == "game_ui.wbtheme") return text;
            return std::nullopt;
        };
        theme_ = std::make_unique<wb::ThemeFile>(ctx, "game_ui.wbtheme", std::move(fileOptions));
        ctx.setTheme(theme_->theme());
    }

    auto& canvas = main.root().add<wb::Canvas>();
    page_ = &canvas;
    pageGone_ = canvas.destroyed.connect([this] { page_ = nullptr; });
    stack_ = &canvas.add<wb::ScreenStack>();
    stack_->layout().anchors = {0, 0, 1, 1};
    stack_->setTransition(kSlide);
    pushedConn_ = stack_->pushed.connect([this](wb::Widget& w) { onPushed(w); });
    poppedConn_ = stack_->popped.connect([this](wb::Widget& w) { onPopped(w); });
    stack_->push<MainMenu>();

    // HUD -> Pause by Start or Escape. The stack does not take back input while the HUD is up
    // (syncStack), so Escape reaches the binding.
    startBinding_ = ctx.commands().bindButton(wb::GamepadButton::Start, wb::ShortcutScope::of(main), [this] {
        if (top() != ScreenId::Hud) return false;
        openPause();
        return true;
    });
    escapeBinding_ = ctx.commands().bindKey(wb::Shortcut{wb::Key::Escape}, wb::ShortcutScope::of(main), [this] {
        if (top() != ScreenId::Hud) return false;
        openPause();
        return true;
    });
}

GameUi::~GameUi() {
    pushedConn_.disconnect();
    poppedConn_.disconnect();
    if (page_) page_->remove(wb::Transition::Immediate);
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
    } else if (auto* p = dynamic_cast<PauseMenu*>(&screen)) {
        pause_ = p;
        p->resume().onClick([this] { resume(); });
        p->settings().onClick([this] { openSettings(); });
        p->quitToMenu().onClick([this] { quitToMenu(); });
        // The inventory is Task 8's; its button waits.
        p->inventory().setEnabled(false);
    }
    syncStack();
    noteTop();
}

void GameUi::onPopped(wb::Widget& screen) {
    const wb::Widget* gone = &screen;
    if (gone == static_cast<wb::Widget*>(lobby_)) lobby_ = nullptr;
    if (gone == static_cast<wb::Widget*>(settings_)) settings_ = nullptr;
    if (gone == static_cast<wb::Widget*>(loading_)) loading_ = nullptr;
    if (gone == static_cast<wb::Widget*>(hud_)) hud_ = nullptr;
    if (gone == static_cast<wb::Widget*>(pause_)) pause_ = nullptr;
    if (gone == static_cast<wb::Widget*>(main_)) main_ = nullptr;
    // The transition is left alone: the pop that is starting uses the one set for the screen it
    // leaves (update and onPushed keep it so).
    stack_->setBackPops(top() != ScreenId::Hud && top() != ScreenId::Loading);
    noteTop();
}

// Back pops, except from the HUD (Escape and Start open the pause menu there) and while loading.
// The next transition is a fade for the pause menu (its pop), a slide otherwise.
void GameUi::syncStack() {
    const ScreenId id = top();
    stack_->setBackPops(id != ScreenId::Hud && id != ScreenId::Loading);
    stack_->setTransition(id == ScreenId::Pause ? kFade : kSlide);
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
    return ScreenId::MainMenu;
}

bool GameUi::gameInputActive() const { return top() == ScreenId::Hud; }

bool GameUi::routeTerminalPointer(std::optional<wb::Vec2>, bool, bool) { return false; }

void GameUi::update(float dt) {
    dt = std::clamp(dt, 0.f, GameWorld::kMaxDt);
    syncStack();
    if (top() == ScreenId::Loading && loading_) {
        loadSeconds_ += dt;
        loading_->setProgress(loadSeconds_ / kLoadingSeconds);
        if (loadSeconds_ >= kLoadingSeconds) {
            stack_->setTransition(kSlide);
            stack_->push<HudScreen>();
        }
    }
    if (gameInputActive()) world_.update(dt, input_);
}

void GameUi::startLoading(std::string_view subject) {
    if (top() != ScreenId::MainMenu && top() != ScreenId::Lobby) return;
    loadSeconds_ = 0;
    stack_->setTransition(kSlide);
    auto& screen = stack_->push<LoadingScreen>();
    screen.setSubject(std::string(subject));
}

void GameUi::play() {
    if (top() == ScreenId::MainMenu) startLoading("Entering the arena");
}

void GameUi::openLobby() {
    if (top() != ScreenId::MainMenu) return;
    stack_->setTransition(kSlide);
    stack_->push<LobbyScreen>(lobbyModel_);
}

void GameUi::openSettings() {
    if (top() != ScreenId::MainMenu && top() != ScreenId::Pause) return;
    stack_->setTransition(kSlide);
    stack_->push<SettingsScreen>(ctx_, uiSettings_);
}

void GameUi::openPause() {
    if (top() != ScreenId::Hud) return;
    stack_->setTransition(kFade);
    stack_->push<PauseMenu>();
}

void GameUi::resume() {
    if (top() != ScreenId::Pause) return;
    stack_->setTransition(kFade);
    stack_->pop();
}

void GameUi::quitToMenu() {
    if (top() == ScreenId::MainMenu || !main_) return;
    world_.reset();
    loadSeconds_ = 0;
    stack_->setTransition(top() == ScreenId::Pause ? kFade : kSlide);
    stack_->popTo(*main_);
}

}  // namespace game
