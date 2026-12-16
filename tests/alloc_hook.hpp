/*
 * Counts heap allocations made by a thread that marked itself real-time (Engine::process marks the audio thread).
 * Include in exactly one translation unit of a test executable.
 */
#ifndef DAW_TEST_ALLOC_HOOK_HPP
#define DAW_TEST_ALLOC_HOOK_HPP

#include "core/daw_core.hpp"

#include <cstdlib>
#include <new>

void *operator new(std::size_t n) {
    if (daw::AllocProbe::current_thread_marked()) daw::AllocProbe::count().fetch_add(1u, std::memory_order_relaxed);
    if (void *p = std::malloc(n != 0u ? n : 1u)) return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t n) {
    if (daw::AllocProbe::current_thread_marked()) daw::AllocProbe::count().fetch_add(1u, std::memory_order_relaxed);
    if (void *p = std::malloc(n != 0u ? n : 1u)) return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }

#endif
