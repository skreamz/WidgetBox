#include "core/screens/hud_screen.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <variant>

#include "core/math.hpp"
#include "core/screens/chat_panel.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/gesture.hpp"

namespace game {

namespace {

constexpr float kPi = 3.14159265f;
constexpr int kQuestIcon = 3;  // the gem of game/items

wb::Vec2 onPlane(wb::Vec3 p) { return {p.x, p.z}; }  // the minimap's plane: x right, y south (+z)

float degrees(float radians) {
    float d = std::fmod(radians * 180.f / kPi, 360.f);
    if (d < 0) d += 360.f;
    return d;
}

// Places w inside a Canvas: a box from (l, t) to (r, b) relative to the anchor fractions.
void place(wb::Widget& w, wb::Anchors a, wb::Insets box) {
    w.layout().anchors = a;
    w.layout().offsets = box;
}

wb::ValueBar& bar(wb::Widget& parent, const char* tag, float height) {
    auto& b = parent.add<wb::ValueBar>();
    b.setTag(tag);
    b.setRange(0, 100).setValueImmediate(100);
    b.layout().preferred.h = height;
    return b;
}

}  // namespace

HudScreen::HudScreen(wb::Context& ctx, GameWorld& world, const GameTextures& textures)
    : world_(world),
      terminal_(ctx, {.size = kTerminalUnits, .pixelsPerUnit = 2, .clearBackground = true, .title = "terminal"}) {
    // The HUD itself takes the pointer (the left button fires), so empty space is not a pass-through.
    setHitTestVisible(true);
    // Fixed glyphs: the system text size does not reach the HUD or the terminal (its own window).
    setFixedTextSize(true);
    terminal_.window().root().setFixedTextSize(true);
    const wb::WorldProjector project = makeProjector(world.camera(), [this] {
        const wb::Window* w = window();
        return w ? w->layoutSize() : wb::Size{};
    });

    // Under everything: the camera's surface. A finger on empty HUD space pans the view (a drag
    // down looks down) and two spread or pinch the field of view. The mouse looks while the
    // player's button for it is held (handleEvent), so the others stay free to fire and to click the
    // terminal.
    camera_ = &add<wb::Panel>();
    camera_->setTag("camera");
    place(*camera_, {0, 0, 1, 1}, {});
    auto& pan = camera_->addGesture<wb::PanRecognizer>();
    pan.setAcceptsMouse(false);
    pan.panned.connect([this](const wb::PanGesture& g) {
        if (g.state == wb::GestureState::Began) lastPan_ = {};
        const bool live = g.state == wb::GestureState::Began || g.state == wb::GestureState::Changed ||
                          g.state == wb::GestureState::Ended;
        if (!live) return;
        const wb::Vec2 d{g.translation.x - lastPan_.x, g.translation.y - lastPan_.y};
        lastPan_ = g.translation;
        if (!takesInput()) return;
        look_.x += d.x * kLookRadiansPerUnit;
        look_.y -= d.y * kLookRadiansPerUnit;
    });
    auto& pinch = camera_->addGesture<wb::PinchRecognizer>();
    pinch.setAcceptsMouse(false);
    pinch.pinched.connect([this](const wb::PinchGesture& g) {
        if (g.state == wb::GestureState::Began) lastScale_ = 1;
        const bool live = g.state == wb::GestureState::Began || g.state == wb::GestureState::Changed ||
                          g.state == wb::GestureState::Ended;
        if (!live || !(g.scale > 0)) return;
        const float ratio = g.scale / lastScale_;
        lastScale_ = g.scale;
        if (takesInput()) zoom_ *= ratio;
    });

    // Then: the name plates and the quest marker, then the damage numbers.
    anchors_ = &add<wb::WorldAnchorLayer>();
    place(*anchors_, {0, 0, 1, 1}, {});
    anchors_->setProjector(project);
    const auto enemies = world.enemies();
    for (std::size_t i = 0; i < kPlates && i < enemies.size(); ++i) {
        const Enemy& e = enemies[i];
        // Faded with distance, never scaled: a scaled plate's text would be shaped again at each
        // raster step its scale passes through.
        const wb::WorldAnchor a{.position{e.pos.x, e.pos.y + kPlateHeight, e.pos.z},
                                .pivot{0.5f, 1.f},
                                .offscreen = wb::Offscreen::Hide,
                                .fadeNear = 25, .fadeFar = 45,
                                .maxDistance = 60};
        auto& panel = anchors_->addAnchored<wb::Panel>(a);
        panel.setTag("nameplate");
        panel.setSpacing(2);
        panel.setHitTestVisible(false);
        auto& name = panel.add<wb::Label>(e.name);
        name.layout().crossAlign = wb::Align::Center;
        auto& hp = panel.add<wb::ValueBar>();
        hp.setTag("nameplate-bar");
        hp.setRange(0, 100).setValueImmediate(e.health);
        hp.layout().preferred = wb::Size{64, 5};
        plates_[i].panel = &panel;
        plates_[i].bar = &hp;
    }
    const wb::Vec3 q = world.questPos();
    quest_ = &anchors_->addAnchored<wb::Label>(
        {.position{q.x, q.y + kQuestMarkerHeight, q.z}, .pivot{0.5f, 1.f}, .offscreen = wb::Offscreen::Edge}, "Quest");
    quest_->setTag("hud-quest");
    quest_->setHitTestVisible(false);

    transients_ = &add<wb::TransientLayer>();
    place(*transients_, {0, 0, 1, 1}, {});
    transients_->setTag("damage");
    transients_->setCapacity(kTransientCapacity);
    transients_->setProjector(project);
    damageKind_ = transients_->addKind({.seconds = 1.f, .velocity{0, -56}, .spread = 24});

    crosshair_ = &add<wb::Crosshair>();
    crosshair_->setShape(wb::Crosshair::Shape::CrossDot);
    place(*crosshair_, {0.5f, 0.5f, 0.5f, 0.5f}, {-25, -25, 25, 25});

    // Top left: the bars.
    auto& bars = add<wb::Column>();
    bars.setSpacing(6);
    place(bars, {0, 0, 0, 0}, {16, 16, 276, 76});
    health_ = &bar(bars, "hud-health", 16);
    health_->setTiming(0.15f, 0.4f, 0.6f);
    shield_ = &bar(bars, "hud-shield", 10);
    stamina_ = &bar(bars, "hud-stamina", 8);

    // Top centre: the compass and the quest's bearing.
    compass_ = &add<wb::Compass>();
    compass_->setTag("hud-compass");
    place(*compass_, {0.5f, 0, 0.5f, 0}, {-150, 12, 150, 44});
    questBearing_ = compass_->addMarker({.icon = textures.items(), .uv = textures.itemUv(kQuestIcon), .size{14, 14}});

    // Top right: the minimap, the score under it.
    minimap_ = &add<wb::Minimap>();
    minimap_->setTag("hud-minimap");
    place(*minimap_, {1, 0, 1, 0}, {-176, 16, -16, 176});
    minimap_->setMap(textures.map(), textures.mapWorldRect()).setRange(18);
    for (std::size_t i = 0; i < kPlates && i < enemies.size(); ++i)
        plates_[i].marker = minimap_->addMarker({.world = onPlane(enemies[i].pos), .size{7, 7}});
    questOnMap_ = minimap_->addMarker({.world = onPlane(q), .icon = textures.items(), .uv = textures.itemUv(kQuestIcon), .size{14, 14}});
    score_ = &add<wb::Counter>();
    score_->setTag("hud-score");
    score_->setGrouping(true).setReserveDigits(6).setPrefix("Score ");
    place(*score_, {1, 0, 1, 0}, {-176, 184, -16, 220});

    // Bottom right: the ammo.
    ammo_ = &add<wb::Counter>(world.ammo());
    ammo_->setTag("hud-ammo");
    ammo_->setReserveDigits(2).setSuffix(" / 30");
    place(*ammo_, {1, 1, 1, 1}, {-176, -104, -16, -64});

    // Left, under the bars: the chat.
    chat_ = &add<ChatPanel>();
    place(*chat_, {0, 0, 0, 0}, {16, 92, 376, 300});

    // Bottom: the prompt bar (GameUi fills it with the commands' prompts).
    prompts_ = &add<wb::Row>();
    prompts_->setTag("prompt-bar");
    prompts_->setSpacing(24);
    place(*prompts_, {0, 1, 1, 1}, {0, -48, 0, 0});

    // On top: the touch controls (shown only while touch is the input family). The stick drives
    // the virtual pad's left stick. It reads both axes: the player strafes as well as walks, so
    // no axis lock. Fire (GameUi runs the fire command on its press) and Jump sit side by side
    // under the right thumb: with Slide::Transfer a thumb slides from one to the other without
    // lifting, and their hit slop takes a press that lands just outside them.
    touch_ = &add<wb::TouchControls>();
    place(*touch_, {0, 0, 1, 1}, {});
    auto& pad = touch_->add<wb::Panel>();
    pad.setTag("touch-pad");
    pad.setHitTestVisible(false);
    place(pad, {0, 1, 0, 1}, {24, -240, 200, -64});
    auto& stick = touch_->add<wb::VirtualStick>();
    stick.setGamepadStick(wb::GamepadStick::Left);
    place(stick, {0, 1, 0, 1}, {24, -240, 200, -64});
    fire_ = &touch_->add<wb::TouchButton>("Fire");
    fire_->setSlide(wb::TouchButton::Slide::Transfer);
    fire_->setHitSlop(wb::Insets::all(kTouchSlop));
    place(*fire_, {1, 1, 1, 1}, {-136, -220, -24, -124});
    auto& jump = touch_->add<wb::TouchButton>("Jump");
    jump.setSlide(wb::TouchButton::Slide::Transfer);
    jump.setHitSlop(wb::Insets::all(kTouchSlop));
    jump.pressed.connect([this] { touchJump_ = true; });
    jump.released.connect([this] { touchJump_ = false; });
    place(jump, {1, 1, 1, 1}, {-248, -160, -152, -84});

    buildTerminal();
    lastPos_ = world.camera().position;
    lastAmmo_ = world.ammo();
}

HudScreen::~HudScreen() = default;

// What the window's hit test finds there (a button's hit slop included): a touch control, or the
// open chat.
bool HudScreen::controlAt(wb::Vec2 windowPoint, wb::PointerType type) const {
    const wb::Window* w = window();
    const wb::Widget* hit = w ? w->widgetAt(windowPoint, type) : nullptr;
    if (!hit) return false;
    if (touch_->isAncestorOf(*hit)) return true;
    return chat_->isOpen() && (hit == chat_ || chat_->isAncestorOf(*hit));
}

void HudScreen::buildTerminal() {
    auto& panel = terminal_.content().add<wb::Panel>();
    panel.setTag("panel");
    panel.setSpacing(10);
    panel.layout().anchors = {0, 0, 1, 1};
    auto& title = panel.add<wb::Label>("ARENA TERMINAL");
    title.layout().crossAlign = wb::Align::Center;
    terminalStatus_ = &panel.add<wb::Label>("Gate: closed");
    terminalStatus_->layout().crossAlign = wb::Align::Center;
    terminalButton_ = &panel.add<wb::Button>("Open gate");
    terminalButton_->setTag("menu-button");
    terminalButton_->layout().crossAlign = wb::Align::Center;
    terminalButton_->onClick([this] {
        ++terminalClicks_;
        terminalStatus_->setText(terminalClicks_ % 2 ? "Gate: open" : "Gate: closed");
    });
    // B on a pad, Escape on the keyboard: the back inputs the focused WorldScreen takes.
    auto& back = panel.add<wb::Label>("");
    back.setRichText(wb::RichText::parse("[prompt=B|Escape] Back"));
    back.layout().crossAlign = wb::Align::Center;
}

bool HudScreen::nearTerminal() const {
    const wb::Vec3 p = world_.camera().position, t = world_.terminalPos();
    const float dx = p.x - t.x, dz = p.z - t.z;
    return dx * dx + dz * dz <= kTerminalReach * kTerminalReach;
}

void HudScreen::sync(float dt) {
    const Camera& cam = world_.camera();

    // Bars and counters (a tag changes only when the band does).
    const float hp = world_.health();
    health_->setValue(hp);
    const char* healthTag = hp < kHealthLow ? "hud-health-low" : "hud-health";
    if (health_->tag() != healthTag) health_->setTag(healthTag);
    shield_->setValue(world_.shield());
    stamina_->setValue(world_.stamina());
    const int rounds = world_.ammo();
    ammo_->setValue(rounds);
    const char* ammoTag = rounds <= kAmmoLow ? "hud-ammo-low" : "hud-ammo";
    if (ammo_->tag() != ammoTag) ammo_->setTag(ammoTag);
    score_->setValue(world_.score());

    // The map and the compass follow the player.
    const wb::Vec2 at = onPlane(cam.position);
    const float heading = degrees(world_.playerHeading());
    minimap_->setView(at, heading);
    compass_->setHeading(heading);
    compass_->setMarkerBearing(questBearing_, wb::Compass::bearing(at, onPlane(world_.questPos())));

    // The plates follow their enemies; a dead enemy's plate and map marker go.
    const auto enemies = world_.enemies();
    for (std::size_t i = 0; i < kPlates && i < enemies.size(); ++i) {
        Plate& p = plates_[i];
        if (!p.panel) continue;
        const Enemy& e = enemies[i];
        if (!e.alive) {
            minimap_->removeMarker(p.marker);
            p.panel->remove(wb::Transition::Immediate);
            p = {};
            continue;
        }
        anchors_->setAnchorPosition(*p.panel, {e.pos.x, e.pos.y + kPlateHeight, e.pos.z});
        p.bar->setValue(e.health);
        minimap_->moveMarker(p.marker, onPlane(e.pos));
    }
    anchors_->reproject();

    // Damage numbers at the hit enemies; each hit flashes the crosshair's marker.
    bool hit = false;
    for (const DamageEvent& d : world_.drainDamage()) {
        transients_->spawnNumber(d.pos, d.amount, damageKind_);
        hit = true;
    }
    if (hit) crosshair_->hitMarker();
    transients_->reproject();

    // The spread opens with ground speed and with each shot.
    float spread = 0;
    if (synced_ && dt > 0) {
        const float dx = cam.position.x - lastPos_.x, dz = cam.position.z - lastPos_.z;
        spread = std::min(1.f, std::sqrt(dx * dx + dz * dz) / dt / 5.f) * 0.6f;
        if (rounds < lastAmmo_) spread += 0.4f;
    }
    crosshair_->setSpread(std::min(spread, 1.f));
    lastPos_ = cam.position;
    lastAmmo_ = rounds;
    synced_ = true;
}

PlayerInput HudScreen::heldInput() {
    PlayerInput in;
    const auto axis = [this](Action plus, Action minus) { return (held(plus) ? 1.f : 0.f) - (held(minus) ? 1.f : 0.f); };
    // A pad's stick y grows downward: forward is -y.
    in.move = {std::clamp(axis(Action::Right, Action::Left) + stick_.x, -1.f, 1.f),
               std::clamp(axis(Action::Forward, Action::Back) - stick_.y, -1.f, 1.f)};
    in.turn = std::clamp(turn_ + axis(Action::TurnRight, Action::TurnLeft), -1.f, 1.f);
    in.fire = held(Action::Fire);
    in.jump = held(Action::Jump) || touchJump_;
    in.sprint = held(Action::Sprint);
    in.look = look_;
    in.zoom = zoom_;
    look_ = {};
    zoom_ = 1;
    for (std::size_t i = 0; i < kActionCount; ++i)
        if (turned_[i]) held_[i] = turned_[i] = false;
    return in;
}

void HudScreen::releaseInput() {
    held_ = {};
    turned_ = {};
    touchJump_ = false;
    lastMouse_.reset();
    stick_ = {};
    turn_ = 0;
    look_ = {};
    zoom_ = 1;
}

// The player's bindings. A release is asked of every action: a mouse's Cancel lets go of them all.
bool HudScreen::handleBindings(const wb::Event& e) {
    if (!controls_) return false;
    const auto* key = std::get_if<wb::KeyEvent>(&e);
    const auto* pointer = std::get_if<wb::PointerEvent>(&e);
    const bool wheel = std::holds_alternative<wb::ScrollEvent>(e);
    if (!key && !pointer && !wheel) return false;
    const bool down = wheel || (key && key->down) || (pointer && pointer->action == wb::PointerAction::Down);
    // A key that stayed down while the HUD had no input (in the pause menu, say) only repeats now.
    // That holds its action again, as a new press would.
    const bool repeat = key && key->repeat;
    // Escape pauses whatever Pause is bound to, also for a player who holds Ctrl or Shift to sprint.
    if (down && !repeat && wb::InputBinding{wb::Key::Escape}.matches(e)) return run_ && run_(Action::Pause);
    wb::Event press = e;
    if (repeat) std::get<wb::KeyEvent>(press).repeat = false;
    bool used = false;
    for (std::size_t i = 0; i < kActionCount; ++i) {
        const auto a = static_cast<Action>(i);
        const std::optional<wb::InputBinding>& b = controls_->binding(a);
        if (!b || !b->matches(press)) continue;
        // A turn of the wheel fires once, as a press of the touch Fire does: it may come a moment before
        // the weapon is ready again.
        if (a == Action::Use || a == Action::Chat || a == Action::Inventory || a == Action::Pause ||
            (a == Action::Fire && wheel)) {
            if (down && !repeat) return run_ && run_(a);  // it may have moved on to another screen
            continue;
        }
        held_[i] = down;
        turned_[i] = wheel;
        used = true;
    }
    return used;
}

// The player's bindings, the mouse's look and the sticks, while the HUD owns the input. Nothing
// else is consumed: the pad's buttons reach GameUi's commands.
bool HudScreen::handleEvent(const wb::Event& e) {
    if (!takesInput()) return wb::Canvas::handleEvent(e);
    if (const auto* p = std::get_if<wb::PointerEvent>(&e); p && p->type == wb::PointerType::Mouse) {
        const bool move = p->action == wb::PointerAction::Move;
        const std::optional<wb::Vec2> from = lastMouse_;
        if (move || p->action == wb::PointerAction::Down) lastMouse_ = p->pos;
        // While Look is held the mouse looks around, at the touch pan's rate.
        if (move && held(Action::Look)) {
            if (from) {
                look_.x += (p->pos.x - from->x) * kLookRadiansPerUnit;
                look_.y -= (p->pos.y - from->y) * kLookRadiansPerUnit;
            }
            return true;
        }
    }
    if (handleBindings(e)) return true;
    if (const auto* a = std::get_if<wb::GamepadAxisEvent>(&e)) {
        switch (a->axis) {
            case wb::GamepadAxis::LeftX: stick_.x = a->value; return true;
            case wb::GamepadAxis::LeftY: stick_.y = a->value; return true;
            case wb::GamepadAxis::RightX: turn_ = a->value; return true;
            default: break;  // the triggers become buttons (RT fires)
        }
    }
    return wb::Canvas::handleEvent(e);
}

wb::Size HudScreen::measure(wb::Size available) {
    ++layoutPasses_;
    return wb::Canvas::measure(available);
}

void HudScreen::arrange(wb::Rect r) {
    ++layoutPasses_;
    wb::Canvas::arrange(r);
}

}  // namespace game
