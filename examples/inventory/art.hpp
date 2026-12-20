// The inventory's pixel art, drawn in code at startup (no image files): an icon per item, the
// placeholders of empty equipment slots, and the skin pieces the theme names (panels, slot frames
// per rarity and state, buttons, tabs, fields, bars, the tooltip card, the focus ring) plus the
// figure behind the paper-doll, the coin, the crest and the salvage bin. Every image is straight
// alpha RGBA8, deterministic, and drawn at two layout units per texel (density 0.5 in the theme).
// GPU-free: tests/examples/inventory checks it.
#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

#include <widgetbox/color.hpp>

#include "items.hpp"

namespace inventory::art {

struct Image {
    int w = 0, h = 0;
    std::vector<std::byte> px;  // w * h * 4
    Image() = default;
    Image(int width, int height);
    wb::Color at(int x, int y) const;
    void set(int x, int y, wb::Color c);
};

inline constexpr int kIconTexels = 24;

// The item's icon: kIconTexels square, its shape from the kind, in its colours, outlined.
Image icon(const Item& item);
// A faint outline of what an empty equipment slot takes (a helm for Head, ...).
Image slotGlyph(Slot s);
// The salvage bin's icon (a brazier).
Image binIcon();

// Slot frames: a kFrameColumns x 3 atlas of kFrameTexels squares. Columns: the five rarities,
// an empty slot, the bin; rows: normal, hover, checked (the selected slot).
inline constexpr int kFrameTexels = 16, kFrameColumns = 7, kFrameSlice = 5;
inline constexpr int kFrameEmpty = 5, kFrameBin = 6;
Image slotFrames();

// The other skin pieces, with the slice (in texels) the theme uses for each.
Image panel();        // 24 x 24, slice 8: the framed panels
Image tooltipCard();  // 16 x 16, slice 6
Image buttons();      // 3 states of 12 x 12 (normal, hover, pressed), slice 4
Image tabs();         // 3 states of 12 x 12 (normal, hover, current), slice 4
Image field();        // 2 states of 12 x 12 (normal, focused), slice 4: the search field, the sort list
Image barTrack();     // 8 x 6, slice 2
Image barFill();      // 8 x 6, slice 2: light, tinted per bar by the theme
Image focusRing();    // 8 x 8, slice 3, hollow
Image thumb();        // 6 x 6, slice 2: scrollbar thumbs
Image chevron();      // 8 x 8, white: the sort list's arrow (a mark, tinted)

Image silhouette();   // 40 x 80: the figure behind the paper-doll
Image coin();         // 12 x 12
Image crest();        // 24 x 24: the header's emblem

}  // namespace inventory::art
