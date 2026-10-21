#pragma once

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

private:
    std::string text_;
};

}  // namespace wb
