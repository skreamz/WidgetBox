#pragma once

#include <optional>
#include <string_view>
#include <vector>

#include "widgetbox/geometry.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup layout
/// @{

/// @cond WB_INTERNAL
namespace detail {
struct BoxItem;
}  // namespace detail
/// @endcond

/// A row that wraps: lays its visible children out side by side at their own widths, from where the
/// layout starts (the left, or the right in a right-to-left layout), and starts a new line below
/// when the next child does not fit. For tags, filter chips and rows of buttons; FlowGrid has
/// columns of one width instead.
///
/// Each line is laid out as a Row of its own. A child is as wide as it measures at the row's inner
/// width, margins included, so a wider one gets that width, on a line of its own (unless its
/// minSize or minContent keeps it wider: then it is cut at the end, as in a Row). The children with a
/// stretch (LayoutParams::stretch) share what their line leaves over, by weight. A line is as tall
/// as its tallest child at its final width, margins included, and crossAlign places each child
/// within its line. The lines stand at the top; height left below them stays empty.
///
/// Measured at a finite width, it is as wide as its widest line and as tall as its lines at that
/// width. At an infinite (or NaN) width all children stand on one line, and at a width of 0 (see
/// LayoutParams::minContent) it is as wide as its widest child. Like Row, it is not hit-test
/// visible and has no accessibility role of its own.
class WrapRow : public Widget {
public:
    WrapRow();
    ~WrapRow() override;

    /// The gap between neighbouring children of a line, in layout units. Default 8.
    ///@{
    WrapRow& setSpacing(float s);
    float spacing() const { return spacing_; }
    ///@}

    /// The gap between lines, in layout units. Default: the same as spacing(), until it is set.
    ///@{
    WrapRow& setLineSpacing(float s);
    float lineSpacing() const { return lineSpacing_.value_or(spacing_); }
    ///@}

    /// The space kept inside the edges, in layout units. `left` is at the side where the layout
    /// starts. Default none.
    ///@{
    WrapRow& setPadding(Insets p);
    Insets padding() const { return padding_; }
    ///@}

    /// Where the children of each line go when they do not fill it (MainAlign). Default Start.
    ///@{
    WrapRow& setMainAlign(MainAlign a);
    MainAlign mainAlign() const { return mainAlign_; }
    ///@}

    /// The number of lines after the last layout (0 before the first, and without visible children).
    int lineCount() const { return lineCount_; }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "WrapRow"; }

private:
    float spacing_ = 8.f;
    std::optional<float> lineSpacing_;
    Insets padding_{};
    MainAlign mainAlign_ = MainAlign::Start;
    int lineCount_ = 0;
    std::vector<detail::BoxItem> items_;  ///< only its memory is kept, so that a layout allocates nothing
};

/// @}

}  // namespace wb
