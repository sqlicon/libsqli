#include "sqli_clock.h"

#include <stddef.h>
#include <windows.h>

bool sqli_clock_monotonic_ms(double *milliseconds)
{
    const double milliseconds_per_second = 1000.0;
    LARGE_INTEGER frequency;
    LARGE_INTEGER counter;

    if (milliseconds == NULL)
        return false;
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0)
        return false;
    if (!QueryPerformanceCounter(&counter))
        return false;

    /* Convert before multiplying to avoid integer overflow. */
    *milliseconds = ((double)counter.QuadPart / (double)frequency.QuadPart)
                  * milliseconds_per_second;
    return true;
}
