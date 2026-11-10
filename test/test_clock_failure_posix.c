#define _POSIX_C_SOURCE 200809L
#include <time.h>
#include <errno.h>
#include "unity.h"

static int failing_clock_gettime(clockid_t clock_id, struct timespec *now)
{
    (void)clock_id;
    (void)now;
    errno = EIO;
    return -1;
}

/* Inject failure without changing the production interface. */
#define clock_gettime failing_clock_gettime
#include "sqli_clock_posix.c"
#undef clock_gettime

void setUp(void) {}
void tearDown(void) {}

static void test_clock_failure_preserves_output(void)
{
    double milliseconds = -1.0;
    TEST_ASSERT_FALSE(sqli_clock_monotonic_ms(&milliseconds));
    TEST_ASSERT_TRUE(milliseconds == -1.0);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_clock_failure_preserves_output);
    return UNITY_END();
}
