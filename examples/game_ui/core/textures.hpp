#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "core/world.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/skin.hpp"

namespace game {

// Procedural RGBA8 images, row-major from the top-left, premultiplied-free (straight alpha).
// Exposed so tests can look at pixels without a renderer.
std::vector<std::uint8_t> itemAtlasPixels();          // 256 x 32: eight 32 x 32 icons
std::vector<std::uint8_t> mapPixels(const GameWorld&);  // 256 x 256: the ground, crates and pillars from above

// The game's generated images, named for the theme and for code:
//   game/panel, game/button, game/button-focus (48 x 48, nine-slice border 12), game/slot (64 x 64),
//   game/items (256 x 32, 8 icons), game/coin (256 x 32, 8 frames: a 12 fps loop) and game/map.
// All resolve whole, at density 1 (one texel per layout unit). The textures belong to the Context
// they were created in and live as long as it does.
struct GameTextures {
    // The world rectangle (x, z) that game/map covers; z grows down the image.
    static constexpr wb::Rect kMapWorldRect{-20, -20, 40, 40};
    static constexpr int kItems = 8;

    // Generates every image and uploads it through ctx.createTexture.
    static GameTextures create(wb::Context& ctx, const GameWorld& world);

    // The name-to-texture lookup for Context::setTextureResolver. It owns a copy of the table, so
    // it stays valid when the GameTextures is moved or destroyed.
    wb::TextureResolver resolver() const;

    wb::TextureId map() const { return map_; }
    wb::TextureId items() const { return items_; }
    // Item `index` (0 to 7: sword, shield, potion, gem, key, scroll, bow, coin) as a uv rect of
    // game/items; an out-of-range index clamps.
    wb::Rect itemUv(int index) const;
    wb::Rect mapWorldRect() const { return kMapWorldRect; }

    struct Entry {
        const char* name;
        wb::TextureId id;
        wb::Size size;
    };

private:
    std::array<Entry, 7> table_{};
    wb::TextureId map_{wb::TextureId::Invalid}, items_{wb::TextureId::Invalid};
};

}  // namespace game
