#pragma once
// A NumberField's text, for the widgets built on one (internal, not installed): whether it is an
// entry, and what it says. Never by formatting the value again, which would have to know how the
// field wrote it.
#include <cstddef>
#include <optional>
#include <string>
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
    // Commits the entry as Enter and a blur do (user code).
    static void commit(NumberField& f) { f.commitEntry(); }
    // The value of its text. An entry may have the decimal separator of the region it was typed in.
    static std::optional<double> evaluate(const NumberField& f) {
        const std::string_view point = regionOf(f).decimalSeparator;
        const std::string typed = f.internalTextForm();
        if (typed == point) return evaluateExpression(f.text(), point);
        std::string text = f.text();
        for (std::size_t at = 0; (at = text.find(typed, at)) != std::string::npos; ++at)
            text.replace(at, typed.size(), 1, '.');
        return evaluateExpression(text, point);
    }
};

}  // namespace wb::detail
