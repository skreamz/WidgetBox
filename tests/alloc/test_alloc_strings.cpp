// Reading the library's own texts allocates nothing, so a widget can read them while it paints.
#include <cstddef>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/strings.hpp"

TEST_CASE("strings: reading a text allocates nothing") {
    using wb::PluralForm;
    using wb::StringId;
    const wb::Strings english;
    wb::Strings set;
    REQUIRE_FALSE(set.set(StringId::EditCut, "a text that is too long for the small string buffer"));
    REQUIRE_FALSE(set.set(StringId::EditCopy, "{{braces}} in a text that is too long for the small string buffer"));
    std::size_t bytes = english.get(StringId::EditCut).size();  // the first read builds the English

    const std::size_t before = wb::test::allocations();
    for (const StringId id : wb::Strings::all()) {
        bytes += english.get(id).size() + set.get(id).size() + set.get(id, PluralForm::One).size();
        bytes += wb::Strings::english(id).size() + wb::Strings::key(id).size();
        bytes += wb::Strings::find(wb::Strings::key(id)) ? 1u : 0u;
    }
    const std::size_t after = wb::test::allocations();
    CHECK(after == before);
    CHECK(bytes > 0);
}
