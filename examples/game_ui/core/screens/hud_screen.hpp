#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>

#include "core/controls.hpp"
#include "core/textures.hpp"
#include "core/world.hpp"
#include "widgetbox/crosshair.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/minimap.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/transients.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_anchor.hpp"
#include "widgetbox/world_screen.hpp"

namespace game {

class ChatPanel;

// The in-game screen, over the 3D scene: health (lagging), shield and stamina bars, ammo and score
// counters, a rotating Circle minimap of game/map with the enemies and the quest, a compass with
// the quest's bearing, the crosshair, a name plate with a health bar over each living enemy
// (Hide mode) and the quest marker (Edge mode) in a WorldAnchorLayer, damage numbers in a
// TransientLayer, the touch controls (stick, Fire, Jump), a prompt bar, the chat, and the in-world
// terminal (a WorldScreen the program draws on the terminal quad).
//
// The HUD keeps its own text size, as games often do: it and the terminal's window are laid out
// for fixed glyphs, so both call Widget::setFixedTextSize(true) and follow only the scale
// preset's font scale, not the system text size the menus follow.
//
// No widget of the HUD takes focus (the input ownership rule): it hears the game's keys as the
// window's modal (GameUi pushes it while it is the top screen), so nothing is focused and the
// D-pad moves no invisible focus. It tests the keys, the mouse's buttons and the wheel with the
// player's bindings (setControls) and keeps what is held; the mouse looks around while Look is held.
// The sticks of any pad (the touch stick is the virtual pad, kVirtualGamepadId) arrive as axis
// events. heldInput() is what they hold now; the input gate (GameUi::gameInputActive) decides
// whether the HUD takes them at all.
//
// The world is mirrored by sync(dt), once per frame after the world's update: it reads every
// value, reprojects the anchors and the transients and turns the world's damage events into
// numbers. Steady-state frames allocate nothing.
class HudScreen : public wb::Canvas {
public:
    static constexpr std::size_t kPlates = 6;
    // The name plate's point: the enemy's feet plus this much up (metres).
    static constexpr float kPlateHeight = 1.2f;
    static constexpr float kQuestMarkerHeight = 2.f;
    // Pad X takes the terminal within this distance on the ground plane (metres).
    static constexpr float kTerminalReach = 3.f;
    static constexpr wb::Size kTerminalUnits{320, 200};
    static constexpr float kHealthLow = 25.f;
    static constexpr int kAmmoLow = 6;
    static constexpr std::size_t kTransientCapacity = 64;
    // Radians of look per unit of a one-finger drag; a drag down looks down.
    static constexpr float kLookRadiansPerUnit = 0.005f;
    // The touch Fire and Jump buttons' hit slop on each edge (layout units).
    static constexpr float kTouchSlop = 12.f;

    HudScreen(wb::Context& ctx, GameWorld& world, const GameTextures& textures);
    ~HudScreen() override;

    // world -> bars, counters, minimap, compass, anchors (reprojected), transients.
    void sync(float dt);

    wb::WorldScreen& terminal() { return terminal_; }
    // Whether the player stands within kTerminalReach of the terminal.
    bool nearTerminal() const;
    // Whether a press at `windowPoint` (layout units) lands on a control of the HUD drawn over the
    // scene: a shown touch control (the stick, Fire, Jump, a button's hit slop included) or the
    // open chat. Such a press is the UI's, never the in-world terminal's behind it.
    bool controlAt(wb::Vec2 windowPoint, wb::PointerType type = wb::PointerType::Touch) const;
    std::size_t anchorCount() const { return anchors_->anchorCount(); }
    std::size_t liveTransients() const { return transients_->liveCount(); }
    std::size_t transientCapacity() const { return transients_->capacity(); }

    // The input the bindings, the sticks and the touch Jump hold now. A pad's fire and the touch Fire
    // are GameUi's fire command.
    // It also hands out the look and the zoom that the mouse and the camera's fingers gathered, and
    // what a turn of the wheel did (it has no release), and resets them.
    PlayerInput heldInput();
    // Forgets every held key, button and stick (the HUD stopped owning the input).
    void releaseInput();
    // The HUD takes game input only while the gate says so (unset: always).
    void setInputGate(std::function<bool()> gate) { gate_ = std::move(gate); }
    // The player's bindings, which must outlive the HUD (without them it takes no keys and no mouse),
    // and what runs an action that happens at once: false when it does not apply now, and the input
    // then passes on. Holding Fire fires on, so the HUD keeps it with the held ones.
    void setControls(const Controls& controls, std::function<bool(Action)> run) {
        controls_ = &controls;
        run_ = std::move(run);
    }

    wb::ValueBar& health() { return *health_; }
    wb::ValueBar& shield() { return *shield_; }
    wb::ValueBar& stamina() { return *stamina_; }
    wb::Counter& ammo() { return *ammo_; }
    wb::Counter& score() { return *score_; }
    wb::Minimap& minimap() { return *minimap_; }
    wb::Compass& compass() { return *compass_; }
    wb::MarkerId questBearing() const { return questBearing_; }
    wb::Crosshair& crosshair() { return *crosshair_; }
    wb::WorldAnchorLayer& anchors() { return *anchors_; }
    wb::TransientLayer& transients() { return *transients_; }
    // Enemy i's name plate, or null once the enemy died.
    wb::Widget* plate(std::size_t i) const { return i < kPlates ? plates_[i].panel : nullptr; }
    wb::Widget& questMarker() { return *quest_; }
    wb::TouchControls& touchControls() { return *touch_; }
    // The touch Fire button (GameUi runs the fire command on its press).
    wb::TouchButton& fireButton() { return *fire_; }
    // The prompt bar along the bottom; GameUi adds the commands' prompts.
    wb::Row& prompts() { return *prompts_; }
    ChatPanel& chat() { return *chat_; }
    wb::Button& terminalButton() { return *terminalButton_; }
    int terminalClicks() const { return terminalClicks_; }

    // Layout passes the HUD's own root has run (measure plus arrange): a relayout of any part of
    // the HUD runs one. For tests that check a screen pushed over it relayouts nothing here.
    std::uint64_t layoutPasses() const { return layoutPasses_; }

    bool handleEvent(const wb::Event& e) override;
    wb::Size measure(wb::Size available) override;
    void arrange(wb::Rect r) override;
    std::string_view typeName() const override { return "HudScreen"; }

private:
    struct Plate {
        wb::Panel* panel = nullptr;
        wb::ValueBar* bar = nullptr;
        wb::MarkerId marker{};
    };
    bool takesInput() const { return !gate_ || gate_(); }
    bool held(Action a) const { return held_[static_cast<std::size_t>(a)]; }
    bool handleBindings(const wb::Event& e);
    void buildTerminal();

    GameWorld& world_;
    wb::WorldScreen terminal_;
    std::function<bool()> gate_;
    const Controls* controls_ = nullptr;
    std::function<bool(Action)> run_;

    wb::WorldAnchorLayer* anchors_ = nullptr;
    wb::TransientLayer* transients_ = nullptr;
    wb::TransientKindId damageKind_{};
    wb::Crosshair* crosshair_ = nullptr;
    wb::ValueBar* health_ = nullptr;
    wb::ValueBar* shield_ = nullptr;
    wb::ValueBar* stamina_ = nullptr;
    wb::Counter* ammo_ = nullptr;
    wb::Counter* score_ = nullptr;
    wb::Minimap* minimap_ = nullptr;
    wb::Compass* compass_ = nullptr;
    wb::MarkerId questOnMap_{}, questBearing_{};
    wb::Label* quest_ = nullptr;
    std::array<Plate, kPlates> plates_{};
    wb::TouchControls* touch_ = nullptr;
    wb::TouchButton* fire_ = nullptr;
    wb::Panel* camera_ = nullptr;
    wb::Vec2 look_{}, lastPan_{};
    float zoom_ = 1, lastScale_ = 1;
    wb::Row* prompts_ = nullptr;
    ChatPanel* chat_ = nullptr;
    wb::Button* terminalButton_ = nullptr;
    wb::Label* terminalStatus_ = nullptr;
    int terminalClicks_ = 0;

    // Held input.
    std::array<bool, kActionCount> held_{};
    std::array<bool, kActionCount> turned_{};  // held by a turn of the wheel: until heldInput() read it
    bool touchJump_ = false;
    std::optional<wb::Vec2> lastMouse_;  // where a look goes on from
    wb::Vec2 stick_{};
    float turn_ = 0;

    // sync's memory: the last position and ammo (the crosshair's spread).
    wb::Vec3 lastPos_{};
    int lastAmmo_ = 0;
    bool synced_ = false;
    std::uint64_t layoutPasses_ = 0;
};

}  // namespace game
