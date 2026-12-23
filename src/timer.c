#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#endif

#include "timer.h"

#ifdef _WIN32
static double g_qpc_freq_inv_us = 0.0;

static void init_qpc_freq(void) {
    if (g_qpc_freq_inv_us == 0.0) {
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        if (freq.QuadPart > 0) {
            g_qpc_freq_inv_us = 1000000.0 / (double)freq.QuadPart;
        }
    }
}

void timer_start(HighResTimer *t) {
    LARGE_INTEGER now;
    init_qpc_freq();
    QueryPerformanceCounter(&now);
    t->start_ticks = (uint64_t)now.QuadPart;
}

double timer_elapsed_us(const HighResTimer *t) {
    LARGE_INTEGER now;
    init_qpc_freq();
    QueryPerformanceCounter(&now);
    uint64_t delta = (uint64_t)now.QuadPart - t->start_ticks;
    return (double)delta * g_qpc_freq_inv_us;
}

double timer_elapsed_ms(const HighResTimer *t) {
    return timer_elapsed_us(t) / 1000.0;
}

#else

void timer_start(HighResTimer *t) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    t->start_ticks = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

double timer_elapsed_us(const HighResTimer *t) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now_ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
    uint64_t delta_ns = now_ns - t->start_ticks;
    return (double)delta_ns / 1000.0;
}

double timer_elapsed_ms(const HighResTimer *t) {
    return timer_elapsed_us(t) / 1000.0;
}

#endif
