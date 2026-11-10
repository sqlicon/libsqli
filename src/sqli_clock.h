#ifndef SQLI_CLOCK_H
#define SQLI_CLOCK_H

#include <stdbool.h>

/**
 * Read monotonic milliseconds from an unspecified origin.
 * Thread-safe; intended for elapsed-time diagnostics, not calendar time.
 * @param milliseconds Output value, unchanged on failure. Must not be NULL.
 * @return true on success, false on clock failure or a NULL output.
 */
bool sqli_clock_monotonic_ms(double *milliseconds);

#endif
