// The media player's own widgets: an SVG icon drawn from the theme, the spectrum it paints
// itself, the shell that switches layouts as the window crosses the width threshold, and the
// driver that ticks simulated playback in step with real time.
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>

#include <widgetbox/layout.hpp>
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

// The window's root: a Column that, after every layout pass that placed it, calls the handler set
// with onLayout (inside afterLayout, where the player may switch layouts, move pages and size the
// grid's cells and the table's columns to the new width).
class Shell : public wb::Column {
public:
    void onLayout(std::function<void()> fn) { handler_ = std::move(fn); }
    // From the handler, after a change of the layout's structure: call it again once the second
    // layout round of this update has placed that change.
    void layoutAgain() { requestAfterLayout(); }
    void arrange(wb::Rect r) override;
    std::string_view typeName() const override { return "Shell"; }

protected:
    void afterLayout() override;

private:
    std::function<void()> handler_;
};

// An invisible widget that, once started, runs its handler every Context update with the real
// time step, until the handler returns false (a normal run's playback: the window redraws only
// while it plays or the spectrum settles).
class TickDriver : public wb::Widget {
public:
    explicit TickDriver(std::function<bool(double)> fn) : fn_(std::move(fn)) { setHitTestVisible(false); }
    void start() { startTicking(); }
    wb::Size measure(wb::Size) override { return {0, 0}; }
    std::string_view typeName() const override { return "TickDriver"; }

protected:
    bool tick(float dt) override { return fn_ && fn_(static_cast<double>(dt)); }

private:
    std::function<bool(double)> fn_;
};

}  // namespace media_player
