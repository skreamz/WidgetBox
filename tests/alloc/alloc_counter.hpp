#pragma once

#include <cstddef>

namespace wb::test {

// The number of global operator new / new[] calls (plain, sized and nothrow; not the aligned
// forms) since the program started. alloc_counter.cpp replaces those operators for the whole
// widgetbox_alloc_tests executable. Read it before and after the measured frames, and assert
// only after the second read: doctest itself allocates.
std::size_t allocations();

}  // namespace wb::test
