#define _POSIX_C_SOURCE 200809L
#include "sqli_clock.h"

#include <stddef.h>
#include <time.h>

bool sqli_clock_monotonic_ms(double *milliseconds)
{
    const double milliseconds_per_second = 1000.0;
    const double nanoseconds_per_millisecond = 1000000.0;
    struct timespec now;

    if (milliseconds == NULL)
        return false;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        return false;

    *milliseconds = (double)now.tv_sec * milliseconds_per_second
                  + (double)now.tv_nsec / nanoseconds_per_millisecond;
    return true;
}
