#pragma once

#include <string_view>

#include "widgetbox/geometry.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup layout
/// @{

/// A responsive grid of widgets: lays its visible children out left to right in rows of equal
/// columns, as many columns as fit at minColumnWidth (clamped by setColumnLimits). With
/// stretchColumns on, the columns widen to fill the width; off, they stay at the minimum width
/// and contentAlign places the group across.
///
/// A child's layout().gridColumnSpan is honoured, clamped to [1, columns()]; a child that does
/// not fit the rest of its row starts the next one. A row is as tall as its tallest child
/// measured at the width it takes (height for width), margins included. In its cell a child is
/// placed by its margin and crossAlign on both axes, as in a Grid; an aspect-ratio child gets the
/// largest box with its ratio in the cell. Hidden children take no cell. gridColumn and gridRow
/// are ignored.
///
/// Measured at an infinite (or NaN) width, the children take one row of min-width columns (the
/// column limits still apply). Like Row, it is not hit-test visible and has no accessibility role
/// of its own.
class FlowGrid : public Widget {
public:
    FlowGrid() { setHitTestVisible(false); }

    /// The narrowest a column may be, in layout units; it decides how many columns fit. Default
    /// 160. Values below 1 count as 1.
    ///@{
    FlowGrid& setMinColumnWidth(float w);
    float minColumnWidth() const { return minColumnWidth_; }
    ///@}

    /// Clamps the column count to [minColumns, maxColumns]. Defaults 1 and 0; a maxColumns of 0
    /// means no maximum. A minColumns below 1 becomes 1, a negative maxColumns 0, and a maxColumns
    /// below minColumns (other than 0) is raised to it. More columns than fit at minColumnWidth
    /// make the columns narrower when stretching, and the group wider than the grid when not.
    ///@{
    FlowGrid& setColumnLimits(int minColumns, int maxColumns);
    int minColumns() const { return minColumns_; }
    int maxColumns() const { return maxColumns_; }
    ///@}

    /// On (the default), the columns share the whole width; off, each column is minColumnWidth
    /// wide and the group is placed across by contentAlign.
    ///@{
    FlowGrid& setStretchColumns(bool on);
    bool stretchColumns() const { return stretchColumns_; }
    ///@}

    /// Where the group of columns sits across the width when not stretching: Start (the default),
    /// Center or End; Fill counts as Start. A group wider than the grid starts at its left edge.
    ///@{
    FlowGrid& setContentAlign(Align a);
    Align contentAlign() const { return contentAlign_; }
    ///@}

    /// The gap between neighbouring columns and between rows, in layout units. Default 8.
    ///@{
    FlowGrid& setSpacing(float s);
    float spacing() const { return spacing_; }
    ///@}

    /// The column count after the last layout (0 before the first).
    int columns() const { return columns_; }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "FlowGrid"; }

private:
    float minColumnWidth_ = 160.f;
    int minColumns_ = 1;
    int maxColumns_ = 0;
    bool stretchColumns_ = true;
    Align contentAlign_ = Align::Start;
    float spacing_ = 8.f;
    int columns_ = 0;
};

/// @}

}  // namespace wb
