#ifndef TIME_UTIL_H
#define TIME_UTIL_H

#include <stdint.h>

#if defined(_WIN32)
#include <windows.h>
static inline void sleep_ms(uint32_t ms) {
    Sleep(ms);
}
static inline uint64_t time_now_ms(void) {
    LARGE_INTEGER freq, counter;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&counter);
    return (uint64_t)((counter.QuadPart * 1000) / freq.QuadPart);
}
#else
#include <time.h>
#include <unistd.h>
static inline void sleep_ms(uint32_t ms) {
    usleep(ms * 1000);
}
static inline uint64_t time_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
#endif

#endif
