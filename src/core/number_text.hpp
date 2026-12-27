#pragma once
// A NumberField's text, for the widgets built on one (internal, not installed): whether it is an
// entry, and what it says. Never by formatting the value again, which would have to know how the
// field wrote it.
#include <optional>
#include <string_view>

#include "number_detail.hpp"
#include "own_text.hpp"
#include "widgetbox/number_field.hpp"

namespace wb::detail {

struct NumberText {
    // Whether the text is not what the field last showed: typed, not committed.
    static bool entry(const NumberField& f) { return f.text() != f.shown_; }
    // Drops the entry, so that a blur has nothing to commit.
    static void dropEntry(NumberField& f) { f.showValue(); }
    // The value of text typed into it.
    static std::optional<double> evaluate(const Widget& f, std::string_view text) {
        return evaluateExpression(text, regionOf(f).decimalSeparator);
    }
};

}  // namespace wb::detail
