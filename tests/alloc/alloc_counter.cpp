#include "alloc_counter.hpp"

#include <atomic>
#include <cstdlib>
#include <new>

// Replaces the global allocation functions for widgetbox_alloc_tests. The aligned forms are not
// replaced (nothing in the measured paths over-aligns), so they keep the library's own.

namespace {

std::atomic<std::size_t> gAllocations{0};

void* counted(std::size_t n) {
    gAllocations.fetch_add(1, std::memory_order_relaxed);
    return std::malloc(n == 0 ? 1 : n);
}

}  // namespace

std::size_t wb::test::allocations() { return gAllocations.load(std::memory_order_relaxed); }

void* operator new(std::size_t n) {
    if (void* p = counted(n)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) {
    if (void* p = counted(n)) return p;
    throw std::bad_alloc();
}
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { return counted(n); }
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept { return counted(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }
