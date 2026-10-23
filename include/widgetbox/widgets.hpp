#pragma once

#include <functional>
#include <string>
#include <utility>

#include "widgetbox/draw.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

// A styled container: lays its children out as a Column inside its style's padding and
// clips them to its bounds. Unlike the layout containers it is hit-test visible, so a card
// blocks what is underneath it.
class Panel : public BoxLayout {
public:
    Panel() : BoxLayout(true) { setHitTestVisible(true); }
    Panel& setSpacing(float s) { spacing_ = s; invalidateLayout(); return *this; }
    Size measure(Size available) override;
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "Panel"; }
    Role role() const override { return Role::Panel; }

protected:
    bool clipsChildren() const override { return true; }
};

class Label : public Widget {
public:
    explicit Label(std::string text) : text_(std::move(text)) {}
    Label& setText(std::string t);
    const std::string& text() const { return text_; }
    // Wrap breaks lines at the content width; elide ends one overflowing line with an ellipsis.
    // Wrap wins when both are set. Both default to off.
    Label& setWrap(bool on);
    bool wrap() const { return wrap_; }
    Label& setElide(bool on);
    bool elide() const { return elide_; }
    // Returns the border-box size: text size plus padding.
    Size measure(Size available) override;
    std::string_view typeName() const override { return "Label"; }
    Role role() const override { return Role::Label; }

protected:
    void paintContent(Painter& p) override;
    // The glyph color; defaults to style().foreground.
    virtual Color textColor() const;

private:
    std::string text_;
    bool wrap_ = false;
    bool elide_ = false;
};

// A clickable text button. It draws its own text in style().foreground. Children the user adds
// (icons) are laid out left to right before the text, 6 apart and vertically centred, each at its
// preferred size. Laying a child out makes it not hit-test visible, so a click on an icon lands
// on the Button.
class Button : public Widget {
public:
    explicit Button(std::string text) : text_(std::move(text)) {}
    // Connects fn to clicked.
    Button& onClick(std::function<void()> fn);
    Button& setText(std::string t);
    const std::string& text() const { return text_; }
    // The children's widths, 6 between items, the text width and the padding; the height is the
    // tallest of the children and the text, plus the padding.
    Size measure(Size available) override;
    // Lays the children out from the content box's left edge; the text follows them.
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "Button"; }
    Role role() const override { return Role::Button; }
    bool focusable() const override { return true; }

    Signal<> clicked;

protected:
    void activate() override { clicked.emit(); }
    void paintContent(Painter& p) override;

private:
    std::string text_;
    Rect textBox_{};  // where the text is drawn, set by arrange
};

// Empty space. Spacer() takes the free space in a Row or Column (layout().stretch = 1) and
// measures {0, 0}; Spacer(size) measures {size, size}. It is not hit-test visible.
class Spacer : public Widget {
public:
    explicit Spacer(float size = 0);
    Size measure(Size available) override;
    std::string_view typeName() const override { return "Spacer"; }

private:
    float size_;
};

enum class Orientation { Horizontal, Vertical };

// A line style().borderWidth thick, filled with style().border. Horizontal measures
// {0, thickness} (a Column stretches it across), vertical {thickness, 0}. It is not hit-test
// visible.
class Separator : public Widget {
public:
    explicit Separator(Orientation o = Orientation::Horizontal) : orientation_(o) { setHitTestVisible(false); }
    Orientation orientation() const { return orientation_; }
    Size measure(Size available) override;
    void paint(Painter& p) override;
    std::string_view typeName() const override { return "Separator"; }
    Role role() const override { return Role::Separator; }

private:
    Orientation orientation_;
};

// How an Image fits its content box. Contain scales it to fit, letterboxed and centred. Cover
// scales it to fill, cropping the uv (never clipping) and centred. Fill stretches it. Natural
// keeps the natural size, centred, cropping the uv where it is larger than the box (CSS
// object-fit: none; not named `None` because X11 defines a `None` macro).
enum class ImageFit { Contain, Cover, Fill, Natural };

// A textured quad. `natural` is the size in layout units the image measures at (plus the
// padding); `uv` is the sub-rect of the texture to show (normalised, {x, y, w, h}).
class Image : public Widget {
public:
    Image(TextureId tex, Size natural, Rect uv = {0, 0, 1, 1});
    Image& setTexture(TextureId tex, Size natural, Rect uv = {0, 0, 1, 1});
    Image& setFit(ImageFit f);
    Image& setTint(Color c);
    TextureId texture() const { return tex_; }
    ImageFit fit() const { return fit_; }
    Color tint() const { return tint_; }
    Size measure(Size available) override;
    std::string_view typeName() const override { return "Image"; }
    Role role() const override { return Role::Image; }

protected:
    void paintContent(Painter& p) override;

private:
    TextureId tex_;
    Size natural_;
    Rect uv_;
    ImageFit fit_ = ImageFit::Contain;
    Color tint_{255, 255, 255, 255};
};

}  // namespace wb
