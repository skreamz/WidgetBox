#pragma once

#include <string_view>

#include "widgetbox/geometry.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup layout
/// @{

/// A responsive grid of widgets: lays its visible children out in rows of equal columns, from the
/// left (from the right in a right-to-left layout, where a margin's `left` is at the right too), as
/// many columns as fit at minColumnWidth (clamped by setColumnLimits). With stretchColumns on, the
/// columns widen to fill the width; off, they stay at the minimum width and contentAlign places the
/// group across.
///
/// A child's layout().gridColumnSpan is honoured, clamped to [1, columns()]; a child that does
/// not fit the rest of its row starts the next one. A row is as tall as its tallest child
/// measured at the width it takes (height for width), margins included. In its cell a child is
/// placed by its margin and crossAlign on both axes, as in a Grid; an aspect-ratio child gets the
/// largest box with its ratio in the cell. Hidden children take no cell. gridColumn and gridRow
/// are ignored.
///
/// Its measured width is all of a finite available width when stretching (the columns fill it,
/// so beside other widgets in a Row it takes all the room it is offered), and the group's width
/// (the columns and the gaps between them) otherwise. Measured at an infinite (or NaN) width, the
/// children take one row of min-width columns (the column limits and step still apply). Like Row,
/// it is not hit-test visible and has no accessibility role of its own.
class FlowGrid : public Widget {
public:
    FlowGrid() { setHitTestVisible(false); }

    /// The narrowest a column may be, in layout units; it decides how many columns fit. Default
    /// 160. 0 or less means the widest visible child's natural width (unbounded measure, margins
    /// included; a span-n child's divided across its n columns and the gaps between them), so the
    /// columns follow the content and the font scale. Other values below 1 count as 1. A child
    /// with layout().minContent raises the minimum to its min-content width (a span-n child's
    /// divided across its columns and gaps); when even one column is narrower, it keeps that
    /// width and overflows the column.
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

    /// Rounds the column count down to a multiple of `step`, after the minimum width and the
    /// column limits have given it; 1 column is always allowed, and minColumns still wins when it
    /// is higher. Default 1 (any count); values below 1 mean 1. With setColumnLimits(1, 4) and a
    /// step of 2 the counts are 4, 2 and 1, never 3, so span-2 children always pair up.
    ///@{
    FlowGrid& setColumnStep(int step);
    int columnStep() const { return columnStep_; }
    ///@}

    /// On (the default), the columns share the whole width; off, each column is minColumnWidth
    /// wide and the group is placed across by contentAlign.
    ///@{
    FlowGrid& setStretchColumns(bool on);
    bool stretchColumns() const { return stretchColumns_; }
    ///@}

    /// Where the group of columns sits across the width when not stretching: Start (the default),
    /// Center or End; Fill counts as Start. A centred or end-aligned group starts on a whole layout
    /// unit; a group wider than the grid starts where the grid does.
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
    int columnStep_ = 1;
    bool stretchColumns_ = true;
    Align contentAlign_ = Align::Start;
    float spacing_ = 8.f;
    int columns_ = 0;
};

/// @}

}  // namespace wb
