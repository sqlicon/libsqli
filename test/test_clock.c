#include "sqli_clock.h"
#include "unity.h"

#include <math.h>
#include <stddef.h>

void setUp(void) {}
void tearDown(void) {}

static void test_clock_rejects_null(void)
{
    TEST_ASSERT_FALSE(sqli_clock_monotonic_ms(NULL));
}

static void test_clock_is_monotonic(void)
{
    enum { sample_count = 10000 };
    double previous = 0.0;
    TEST_ASSERT_TRUE(sqli_clock_monotonic_ms(&previous));
    TEST_ASSERT_TRUE(isfinite(previous));
    for (int i = 0; i < sample_count; ++i) {
        double current = 0.0;
        TEST_ASSERT_TRUE(sqli_clock_monotonic_ms(&current));
        TEST_ASSERT_TRUE(isfinite(current));
        TEST_ASSERT_TRUE(current >= previous);
        previous = current;
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_clock_rejects_null);
    RUN_TEST(test_clock_is_monotonic);
    return UNITY_END();
}
