#pragma once
// A language for the tests of the bridges: every text of the library between "<" and ">", with its
// placeholders, so a text that did not come from the table shows.
#include <doctest/doctest.h>

#include <string>

#include <widgetbox/strings.hpp>

inline wb::Strings markedStrings() {
    wb::Strings s;
    const auto ids = wb::Strings::all();
    for (const wb::StringId id : ids) CHECK_FALSE(s.set(id, "<" + std::string(wb::Strings::english(id)) + ">"));
    return s;
}
