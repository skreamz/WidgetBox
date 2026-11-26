#pragma once
// The game input window (Layer 3e) that the GPU crispness and parity cases draw: one button
// prompt per family and a pressed touch control set, all on core widgets. The SDL3 GPU suite
// (test_gpu_game_input.cpp) and the Vulkan parity suite (parity_scenes.hpp,
// test_vk_game_input_parity.cpp) both build it. The caller installs wb::text when it has it.
#include "widgetbox/button_prompt.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/widgets.hpp"

namespace wb::test {

// What buildGameInputWindow made.
struct GameInputWindow {
    Window* window = nullptr;
    Canvas* content = nullptr;  // holds everything below: the widget a case isolates
    VirtualStick* stick = nullptr;
    TouchButton* button = nullptr;
};

// 240 x 160 layout units at dpi scale `scale` (pixel size 240 s x 160 s), cleared to the theme
// background, the input family Touch (so the touch controls show):
// - a row of prompts, each pinned to its family: A on Xbox (a letter), B on PlayStation (the
//   circle shape), X on Nintendo, Y on the generic pad, and a Ctrl+S keycap (KeyboardMouse), the
//   last with a label;
// - a TouchControls layer holding a Fixed VirtualStick (radius 36) held by touch 1 with its knob
//   pushed right and up, and a TouchButton held down by touch 2 (Pressed).
// The press is a second old when it returns, so no style transition is in flight.
inline GameInputWindow buildGameInputWindow(Context& ctx, float scale) {
    GameInputWindow g;
    ctx.setInputFamily(InputFamily::Touch);
    g.window = &ctx.createWindow({.size{240, 160}, .dpiScale = scale, .clearBackground = true});
    auto& canvas = g.window->root().add<Canvas>();
    g.content = &canvas.add<Canvas>();
    g.content->layout().anchors = {0, 0, 1, 1};
    auto& row = g.content->add<Row>();
    row.setSpacing(6);
    row.layout().offsets = {8, 8, 232, 48};
    row.add<ButtonPrompt>(GamepadButton::A).setFamily(InputFamily::Xbox);
    row.add<ButtonPrompt>(GamepadButton::B).setFamily(InputFamily::PlayStation);
    row.add<ButtonPrompt>(GamepadButton::X).setFamily(InputFamily::Nintendo);
    row.add<ButtonPrompt>(GamepadButton::Y).setFamily(InputFamily::Gamepad);
    row.add<ButtonPrompt>(GamepadButton::Start, "Save")
        .setKey(Shortcut{.key = Key::S, .ctrl = true})
        .setFamily(InputFamily::KeyboardMouse);
    auto& controls = g.content->add<TouchControls>();
    controls.layout().anchors = {0, 0, 1, 1};
    g.stick = &controls.add<VirtualStick>();
    g.stick->setMode(VirtualStick::Mode::Fixed).setRadius(36);
    g.stick->layout().offsets = {8, 72, 88, 152};
    g.button = &controls.add<TouchButton>("A");
    g.button->layout().offsets = {150, 92, 226, 144};
    ctx.update(0);
    const Vec2 c = g.stick->mapRectToWindow(g.stick->bounds()).center();
    const Vec2 b = g.button->mapRectToWindow(g.button->bounds()).center();
    constexpr auto T = PointerType::Touch;
    ctx.queueEvent(g.window->id(), PointerEvent{PointerAction::Down, T, c, 0, 1});
    ctx.queueEvent(g.window->id(), PointerEvent{PointerAction::Down, T, b, 0, 2});
    ctx.update(0);
    ctx.queueEvent(g.window->id(), PointerEvent{PointerAction::Move, T, {c.x + 21.5f, c.y - 13.25f}, 0, 1});
    ctx.update(0);
    ctx.update(1);
    return g;
}

}  // namespace wb::test
