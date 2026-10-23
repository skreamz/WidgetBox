#pragma once

#include <vector>

#include "widgetbox/geometry.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

// Layout containers (Row, Column, Grid, Canvas) are not hit-test visible: a click on their empty
// space reaches whatever is underneath. Panel, a styled card, stays hit-test visible.

// Shared implementation of Row and Column; not meant to be used directly.
class BoxLayout : public Widget {
public:
    Size measure(Size available) override;
    void arrange(Rect r) override;

protected:
    explicit BoxLayout(bool vertical) : vertical_(vertical) {}
    float spacing_ = 0;
    Insets padding_{};

private:
    bool vertical_;
};

class Row : public BoxLayout {
public:
    Row() : BoxLayout(false) { setHitTestVisible(false); }
    Row& setSpacing(float s) { spacing_ = s; invalidateLayout(); return *this; }
    Row& setPadding(Insets p) { padding_ = p; invalidateLayout(); return *this; }
    std::string_view typeName() const override { return "Row"; }
};

class Column : public BoxLayout {
public:
    Column() : BoxLayout(true) { setHitTestVisible(false); }
    Column& setSpacing(float s) { spacing_ = s; invalidateLayout(); return *this; }
    Column& setPadding(Insets p) { padding_ = p; invalidateLayout(); return *this; }
    std::string_view typeName() const override { return "Column"; }
};

// Columns split the width by stretch weight (weight 0 = size to content); rows size to content.
class Grid : public Widget {
public:
    Grid() { setHitTestVisible(false); }
    Grid& setColumns(std::vector<float> stretch) { columns_ = std::move(stretch); invalidateLayout(); return *this; }
    Grid& setSpacing(Vec2 s) { spacing_ = s; invalidateLayout(); return *this; }
    Size measure(Size available) override;
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "Grid"; }

private:
    std::vector<float> columns_;
    Vec2 spacing_{};
};

// Children are placed by anchors + offsets relative to this widget's bounds.
class Canvas : public Widget {
public:
    Canvas() { setHitTestVisible(false); }
    Size measure(Size available) override;
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "Canvas"; }
};

}  // namespace wb
