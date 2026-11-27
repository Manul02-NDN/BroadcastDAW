#include <cstdlib>
#include <new>

#include <catch2/catch_session.hpp>

#include "core/RtAudioSafety.h"

#ifdef DAW_ENABLE_RT_ALLOC_TRAP
void* operator new(std::size_t size) {
    daw::core::RtAllocTracker::recordViolation();
    if (size == 0) size = 1;
    if (void* p = std::malloc(size)) return p;
    throw std::bad_alloc();
}

void* operator new[](std::size_t size) {
    daw::core::RtAllocTracker::recordViolation();
    if (size == 0) size = 1;
    if (void* p = std::malloc(size)) return p;
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
#endif

int main(int argc, char* argv[]) {
    return Catch::Session().run(argc, argv);
}
