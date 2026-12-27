#pragma once

#include <cstdint>
#include <thread>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#elif defined(__linux__)
    #include <pthread.h>
    #include <sched.h>
#endif

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
    #include <immintrin.h>
#endif

namespace chronobook {

// Hints to the CPU that we are inside a spin-wait loop.
// Reduces pipeline-flush latency when new data arrives and saves core power.
inline void cpu_pause() noexcept {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
    _mm_pause();
#elif defined(__aarch64__) || defined(__arm__)
    __asm__ __volatile__("yield" ::: "memory");
#else
    std::this_thread::yield();
#endif
}

// Pins the calling thread to a specific logical CPU core (0-indexed).
// Returns true if the OS accepted the affinity mask.
inline bool pin_current_thread(int core_id) noexcept {
    if (core_id < 0) {
        return false;
    }
    const unsigned int hw_cores = std::thread::hardware_concurrency();
    if (hw_cores > 0 && static_cast<unsigned int>(core_id) >= hw_cores) {
        return false;
    }

#if defined(_WIN32)
    if (core_id >= static_cast<int>(sizeof(DWORD_PTR) * 8)) {
        return false;
    }
    const HANDLE thread = GetCurrentThread();
    const DWORD_PTR mask = static_cast<DWORD_PTR>(1) << core_id;
    if (SetThreadAffinityMask(thread, mask) == 0) {
        return false;
    }
    (void)SetThreadPriority(thread, THREAD_PRIORITY_HIGHEST);
    return true;
#elif defined(__linux__)
    if (core_id >= CPU_SETSIZE) {
        return false;
    }
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(core_id, &cpuset);
    return pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset) == 0;
#else
    return false;
#endif
}

}  // namespace chronobook