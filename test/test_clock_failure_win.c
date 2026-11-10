#include <windows.h>
#include "unity.h"

static BOOL frequency_available;
static BOOL counter_available;
static LONGLONG frequency_value;

static BOOL test_query_frequency(LARGE_INTEGER *frequency)
{
    frequency->QuadPart = frequency_value;
    return frequency_available;
}

static BOOL test_query_counter(LARGE_INTEGER *counter)
{
    counter->QuadPart = 0;
    return counter_available;
}

/* Inject failures without changing the production interface. */
#define QueryPerformanceFrequency test_query_frequency
#define QueryPerformanceCounter test_query_counter
#include "sqli_clock_win.c"
#undef QueryPerformanceFrequency
#undef QueryPerformanceCounter

void setUp(void)
{
    frequency_available = TRUE;
    counter_available = TRUE;
    frequency_value = 1;
}
void tearDown(void) {}

static void check_failure(void)
{
    double milliseconds = -1.0;
    TEST_ASSERT_FALSE(sqli_clock_monotonic_ms(&milliseconds));
    TEST_ASSERT_TRUE(milliseconds == -1.0);
}

static void test_frequency_failure(void)
{
    frequency_available = FALSE;
    check_failure();
}

static void test_invalid_frequency(void)
{
    frequency_value = 0;
    check_failure();
    frequency_value = -1;
    check_failure();
}

static void test_counter_failure(void)
{
    counter_available = FALSE;
    check_failure();
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_frequency_failure);
    RUN_TEST(test_invalid_frequency);
    RUN_TEST(test_counter_failure);
    return UNITY_END();
}
