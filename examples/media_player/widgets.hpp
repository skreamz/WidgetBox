// The media player's own widgets: an SVG icon drawn from the theme and the spectrum it paints
// itself.
#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>

#include <widgetbox/widget.hpp>
#include <widgetbox/widgets.hpp>

#include "library.hpp"

namespace media_player {

// A square icon, `size` layout units, drawn entirely by its style: the theme gives each tag
// (Icon.play, Icon.library, ...) an SVG skin, image("icons/<name>.svg"), tinted with skin-tint.
// Put inside a Button it is laid out before the text and the clicks land on the Button.
class Icon : public wb::Widget {
public:
    explicit Icon(std::string_view tag, float size = 24) : size_(size) {
        setTag(std::string(tag));
        setHitTestVisible(false);
    }
    wb::Size measure(wb::Size) override { return {size_, size_}; }
    std::string_view typeName() const override { return "Icon"; }

private:
    float size_;
};

// kBands bars in the theme's accent, rising from a baseline, with a faint reflection below it.
// setLevels takes the heights (0 to 1); nothing here animates by itself, the player sets new
// levels as playback moves.
class Spectrum : public wb::Widget {
public:
    // It measures kMinHeight tall; given more (a stretch), the bars grow to kMaxHeight, centred.
    static constexpr float kMinHeight = 72, kMaxHeight = 220;
    Spectrum() { setHitTestVisible(false); }
    void setLevels(std::span<const float, kBands> levels);
    const std::array<float, kBands>& levels() const { return levels_; }
    wb::Size measure(wb::Size available) override;
    std::string_view typeName() const override { return "Spectrum"; }

protected:
    void paintContent(wb::Painter& p) override;

private:
    std::array<float, kBands> levels_{};
};

}  // namespace media_player
