/*
 * CBMC harnesses for src/sqli_temporal.c:
 *   - sqli_date_parse & sqli_date_format
 *   - sqli_datetime_parse_iso & sqli_datetime_format_iso
 *   - sqli_interval_parse & sqli_interval_format
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "libsqli/sqli_temporal.h"

void harness_date_parse_and_format(void)
{
    char text[12];
    size_t len;
    __CPROVER_assume(len <= sizeof(text));
    bool is_null;

    sqli_date_t d;
    if (sqli_date_parse(&d, text, len, is_null) == SQLI_OK) {
        char out[16];
        size_t cap;
        __CPROVER_assume(cap <= sizeof(out));
        size_t req = 0;
        bool out_null = false;
        sqli_status st = sqli_date_format(&d, out, cap, &req, &out_null);
        if (st == SQLI_OK && !out_null) {
            __CPROVER_assert(req == 11 && req <= cap, "date format is YYYY-MM-DD + NUL");
            __CPROVER_assert(out[req - 1] == '\0', "date format must be NUL-terminated");
        }
    }
}

void harness_datetime_parse_iso(void)
{
    char text[32];
    size_t len;
    __CPROVER_assume(len <= sizeof(text));
    bool is_null;

    sqli_datetime_t *dt = NULL;
    if (sqli_datetime_create(&dt) != SQLI_OK)
        return;

    if (sqli_datetime_parse_iso(dt, text, len, is_null) == SQLI_OK) {
        char out[40];
        size_t cap;
        __CPROVER_assume(cap <= sizeof(out));
        size_t req = 0;
        bool out_null = false;
        sqli_status st = sqli_datetime_format_iso(dt, out, cap, &req, &out_null);
        if (st == SQLI_OK && !out_null) {
            __CPROVER_assert(req >= 20 && req <= cap, "ISO datetime length fits capacity");
            __CPROVER_assert(out[req - 1] == '\0', "ISO datetime must be NUL-terminated");
        }
    }
    sqli_datetime_destroy(dt);
}

void harness_interval_parse_and_format(void)
{
    sqli_temporal_range_t range;
    char text[24];
    size_t len;
    __CPROVER_assume(len <= sizeof(text));
    bool is_null;

    sqli_interval_t *iv = NULL;
    if (sqli_interval_create(&iv) != SQLI_OK)
        return;

    if (sqli_interval_parse(iv, &range, text, len, is_null) == SQLI_OK) {
        char out[48];
        size_t cap;
        __CPROVER_assume(cap <= sizeof(out));
        size_t req = 0;
        bool out_null = false;
        sqli_status st = sqli_interval_format(iv, out, cap, &req, &out_null);
        if (st == SQLI_OK && !out_null) {
            __CPROVER_assert(req >= 2 && req <= cap, "interval format fits capacity");
            __CPROVER_assert(out[req - 1] == '\0', "interval format must be NUL-terminated");
        }
    }
    sqli_interval_destroy(iv);
}
