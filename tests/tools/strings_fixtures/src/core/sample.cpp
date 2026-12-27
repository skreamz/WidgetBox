// Read by check_strings.cmake only, never compiled. "A comment is no text."
#include "No such header.hpp"
void sample(Label& label, const Box& b) {
    if (label.broken()) throw std::logic_error("Thrown; for developers [1]");
    throw std::runtime_error(
        "Thrown from "
        "two lines");
    label.setText('"', "lower");  // "Behind the code"
    label.setText("Save; or [not] \"now\"\n");
    label.setText("Name");
    label.setText("OK");
    if (label.broken()) throw std::logic_error("Thrown; again"); else label.setText("After a throw");
}
