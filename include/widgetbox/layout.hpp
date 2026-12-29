#pragma once

#include <vector>

#include "widgetbox/geometry.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup layout
/// @{

/// @file
/// Layout containers (Row, Column, Grid, Canvas) are not hit-test visible: a click on their empty
/// space reaches whatever is underneath. Panel, a styled card, stays hit-test visible.
///
/// In a right-to-left layout (Widget::layoutDirection) Row, Column and Grid start at the right:
/// `left` in a margin or a padding, and Align::Start, are at the side where the layout starts.
/// Children that do not fit are cut at the other side. A Canvas keeps its places (setMirrored).

/// Shared implementation of Row and Column; not meant to be used directly.
class BoxLayout : public Widget {
public:
    Size measure(Size available) override;
    void arrange(Rect r) override;

protected:
    explicit BoxLayout(bool vertical) : vertical_(vertical) {}
    float spacing_ = 0;
    Insets padding_{};
    /// What setMainAlign set (Row, Column and Panel).
    MainAlign mainAlign_ = MainAlign::Start;

private:
    bool vertical_;
};

/// Lays out its visible children side by side from where the layout starts (the left, or the right
/// in a right-to-left layout) at their measured widths. Spare width goes to the children with a
/// stretch (LayoutParams::stretch), by weight; a shortfall shrinks every child toward its minSize.
/// crossAlign places each child vertically.
class Row : public BoxLayout {
public:
    Row() : BoxLayout(false) { setHitTestVisible(false); }
    /// The gap between neighbouring children, and the space kept inside the edges, in layout
    /// units.
    ///@{
    Row& setSpacing(float s) { spacing_ = s; invalidateLayout(); return *this; }
    Row& setPadding(Insets p) { padding_ = p; invalidateLayout(); return *this; }
    ///@}
    /// Where the children go when they do not fill the width (MainAlign). Default Start.
    ///@{
    Row& setMainAlign(MainAlign a) { mainAlign_ = a; invalidateLayout(); return *this; }
    MainAlign mainAlign() const { return mainAlign_; }
    ///@}
    std::string_view typeName() const override { return "Row"; }
};

/// Lays out its visible children top to bottom at their measured heights. Spare height goes to
/// the children with a stretch (LayoutParams::stretch), by weight; a shortfall shrinks every
/// child toward its minSize. crossAlign places each child horizontally.
class Column : public BoxLayout {
public:
    Column() : BoxLayout(true) { setHitTestVisible(false); }
    /// The gap between neighbouring children, and the space kept inside the edges, in layout
    /// units.
    ///@{
    Column& setSpacing(float s) { spacing_ = s; invalidateLayout(); return *this; }
    Column& setPadding(Insets p) { padding_ = p; invalidateLayout(); return *this; }
    ///@}
    /// Where the children go when they do not fill the height (MainAlign). Default Start.
    ///@{
    Column& setMainAlign(MainAlign a) { mainAlign_ = a; invalidateLayout(); return *this; }
    MainAlign mainAlign() const { return mainAlign_; }
    ///@}
    std::string_view typeName() const override { return "Column"; }
};

/// Columns split the width by stretch weight (weight 0 = size to content; columns past the list
/// weigh 1). Rows size to content by default; rows given a weight > 0 by setRows share the height
/// left after the content rows and spacing, by weight (rows past the list weigh 0). As with
/// setColumns, a list longer than the rows in use adds empty rows, each adding row spacing.
/// A row is as tall as its tallest cell measured at the width its columns give it (height for
/// width), so a wrapping Label in a narrow column gets the lines it needs.
class Grid : public Widget {
public:
    Grid() { setHitTestVisible(false); }
    /// The stretch weight of each column and row (see the class description).
    ///@{
    Grid& setColumns(std::vector<float> stretch) { columns_ = std::move(stretch); invalidateLayout(); return *this; }
    Grid& setRows(std::vector<float> stretch) { rows_ = std::move(stretch); invalidateLayout(); return *this; }
    ///@}
    /// The gaps between columns (x) and between rows (y), in layout units.
    Grid& setSpacing(Vec2 s) { spacing_ = s; invalidateLayout(); return *this; }
    Size measure(Size available) override;
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "Grid"; }

private:
    std::vector<float> columns_;
    std::vector<float> rows_;
    Vec2 spacing_{};
};

/// Children are placed by anchors + offsets relative to this widget's bounds.
class Canvas : public Widget {
public:
    Canvas() { setHitTestVisible(false); }
    /// With it on, children are placed by their anchors and offsets against this canvas's
    /// bounds intersected with window()->safeRect(), not its whole bounds: a HUD whose window
    /// does not respect the safe area keeps corner widgets clear of notches and overscan.
    /// Default off.
    Canvas& setSafeArea(bool on);
    bool safeArea() const { return safeArea_; }
    /// Whether the children's places are reflected in a right-to-left layout: `left` in anchors and
    /// offsets then counts from the right edge, and crossAlign's Start is there. Default off: a
    /// canvas keeps its places in both directions, as a HUD's corners are a choice of their own.
    /// Either way the safe area stays the screen's, and what is inside the children mirrors by
    /// itself. Left to right it changes nothing.
    ///@{
    Canvas& setMirrored(bool on);
    bool mirrorsPlaces() const { return mirrorsPlaces_; }
    ///@}
    Size measure(Size available) override;
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "Canvas"; }

private:
    bool safeArea_ = false;
    bool mirrorsPlaces_ = false;
};

/// @}

}  // namespace wb
