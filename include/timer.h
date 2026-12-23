#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

typedef struct {
    uint64_t start_ticks;
} HighResTimer;

void timer_start(HighResTimer *t);
double timer_elapsed_ms(const HighResTimer *t);
double timer_elapsed_us(const HighResTimer *t);

#endif /* TIMER_H */
