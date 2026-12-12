#include "allocation_failure.hpp"
#include <cstdlib>
#include <new>

thread_local int kinoko::test::allocations_before_failure = -1;

void* operator new(std::size_t size) {
    using kinoko::test::allocations_before_failure;
    if (allocations_before_failure == 0) {
        allocations_before_failure = -1;
        throw std::bad_alloc();
    }
    if (allocations_before_failure > 0) --allocations_before_failure;
    if (auto* value = std::malloc(size ? size : 1)) return value;
    throw std::bad_alloc();
}

void operator delete(void* value) noexcept { std::free(value); }
void operator delete(void* value, std::size_t) noexcept { std::free(value); }
