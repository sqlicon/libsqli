/*
 * CBMC harnesses for src/sqli_types.c and sqli_decode_ifx_int8 in src/sqli_dispatch.c.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sqli_legacy_types.h"
#include "libsqli/sqli.h"
#include "sqli_protocol_internal.h"

void harness_decode_ifx_int8(void)
{
    uint8_t buf10[10];
    bool is_null = false;
    bool pass_null_buf;
    bool pass_null_flag;

    int64_t v = sqli_decode_ifx_int8(pass_null_buf ? NULL : buf10,
                                     pass_null_flag ? NULL : &is_null);
    if (pass_null_buf && !pass_null_flag) {
        __CPROVER_assert(is_null && v == 0, "NULL buf10 must yield null=true, val=0");
    }
}

void harness_encode_decimal(void)
{
    uint8_t precision;
    uint8_t scale;
    int negative;
    uint8_t digits[32];
    size_t buf_size;
    __CPROVER_assume(buf_size <= 40);
    uint8_t buf[40];

    size_t n = sqli_encode_decimal(buf, buf_size, precision, scale, negative, digits);
    __CPROVER_assert(n <= buf_size, "encoded decimal length must fit buf_size");
}

void harness_decode_decimal(void)
{
    uint8_t buf[40];
    size_t buf_size;
    __CPROVER_assume(buf_size <= 40);
    uint8_t precision;

    uint8_t scale = 0;
    int negative = 0;
    uint8_t digits[32];

    int rc = sqli_decode_decimal(buf, buf_size, precision, &scale, &negative, digits);
    if (rc >= 0) {
        __CPROVER_assert(rc == (int)precision, "return value matches precision");
    }
}

void harness_datetime_legacy(void)
{
    int y, m, d, H, M, S;
    unsigned int frac;
    uint8_t buf[20];
    size_t buf_size;
    __CPROVER_assume(buf_size <= 20);

    size_t n = sqli_encode_datetime(y, m, d, H, M, S, frac, buf, buf_size);
    __CPROVER_assert(n <= buf_size, "encoded datetime length must fit buf_size");

    uint8_t raw[20];
    size_t raw_len;
    __CPROVER_assume(raw_len <= 20);
    int oy, om, od, oH, oM, oS;
    unsigned int ofrac;
    sqli_decode_datetime(raw, raw_len, &oy, &om, &od, &oH, &oM, &oS, &ofrac);
}

void harness_timestamp_to_epoch(void)
{
    sqli_timestamp_t ts;
    (void)sqli_timestamp_to_epoch_sec(&ts);
    (void)sqli_timestamp_to_epoch_ms(&ts);
    (void)sqli_timestamp_to_epoch_days(&ts);
}

void harness_timestamp_from_epoch(void)
{
    sqli_timestamp_t ts;
    int64_t sec;
    int64_t ms;
    int32_t days;

    sqli_timestamp_from_epoch_sec(&ts, sec);
    sqli_timestamp_from_epoch_ms(&ts, ms);
    sqli_timestamp_from_epoch_days(&ts, days);
}
