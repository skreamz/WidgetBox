#pragma once

#include <functional>
#include <string>

#include "widgetbox/layout.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

// A styled container: lays its children out as a Column inside its style's padding and
// clips them to its bounds.
class Panel : public BoxLayout {
public:
    Panel() : BoxLayout(true) {}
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
};

// A clickable text button. Its internal Label is not hit-test visible, so clicks on the text land
// on the Button, and it paints in the Button's foreground color.
class Button : public Widget {
public:
    explicit Button(std::string text);
    // Connects fn to clicked.
    Button& onClick(std::function<void()> fn);
    Button& setText(std::string t);
    const std::string& text() const { return label_->text(); }
    // The label's size plus the style padding.
    Size measure(Size available) override;
    // Lays the label out in the content box (bounds inset by the style padding).
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "Button"; }
    Role role() const override { return Role::Button; }
    bool focusable() const override { return true; }

    Signal<> clicked;

protected:
    void activate() override { clicked.emit(); }

private:
    Label* label_;
};

}  // namespace wb
