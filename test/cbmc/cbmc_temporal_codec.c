/*
 * CBMC harnesses for src/sqli_temporal_codec.c:
 *   - sqli_temporal_decode_range & sqli_temporal_wire_size
 *   - sqli_date_decode_wire & sqli_date_encode_wire
 *   - sqli_datetime_decode_wire & sqli_datetime_encode_wire
 *   - sqli_interval_decode_wire & sqli_interval_encode_wire
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "libsqli/sqli_temporal.h"
#include "sqli_temporal_codec.h"

void harness_temporal_decode_range(void)
{
    uint16_t qualifier;
    bool interval;
    sqli_temporal_range_t range;
    size_t width = 0;

    sqli_status st1 = sqli_temporal_decode_range(qualifier, interval, &range);
    sqli_status st2 = sqli_temporal_wire_size(qualifier, interval, &width);
    __CPROVER_assert(st1 == st2, "decode_range and wire_size must agree on validity");
    if (st2 == SQLI_OK) {
        __CPROVER_assert(width >= 1 && width <= SQLI_TEMPORAL_WIRE_CAPACITY,
                         "wire size must be within capacity");
    }
}

void harness_date_decode_wire(void)
{
    uint8_t bytes[SQLI_DATE_WIRE_SIZE];
    sqli_date_t out;
    sqli_status st = sqli_date_decode_wire(bytes, sizeof(bytes), &out);
    if (st == SQLI_OK) {
        __CPROVER_assert(sqli_date_validate(&out) == SQLI_OK,
                         "decoded date must pass sqli_date_validate");
    }
}

void harness_date_encode_wire(void)
{
    sqli_date_t orig;
    size_t capacity;
    __CPROVER_assume(capacity <= SQLI_DATE_WIRE_SIZE + 2);
    uint8_t bytes[SQLI_DATE_WIRE_SIZE + 2];
    size_t len = 0;

    sqli_status st = sqli_date_encode_wire(&orig, bytes, capacity, &len);
    if (st == SQLI_OK) {
        __CPROVER_assert(len == SQLI_DATE_WIRE_SIZE && len <= capacity,
                         "date wire size must be 4 and fit capacity");
    }
}

void harness_datetime_decode_wire(void)
{
    uint16_t qualifier;
    size_t length;
    __CPROVER_assume(length <= SQLI_TEMPORAL_WIRE_CAPACITY + 2);
    uint8_t bytes[SQLI_TEMPORAL_WIRE_CAPACITY + 2];

    sqli_datetime_t *out = NULL;
    if (sqli_datetime_create(&out) != SQLI_OK)
        return;

    (void)sqli_datetime_decode_wire(bytes, length, qualifier, out);
    sqli_datetime_destroy(out);
}

void harness_datetime_encode_wire(void)
{
    uint16_t qualifier;
    size_t capacity;
    __CPROVER_assume(capacity <= SQLI_TEMPORAL_WIRE_CAPACITY + 2);

    sqli_datetime_parts_t parts;
    sqli_datetime_t *val = NULL;
    if (sqli_datetime_create(&val) != SQLI_OK)
        return;

    if (sqli_datetime_set_parts(val, &parts) == SQLI_OK) {
        uint8_t bytes[SQLI_TEMPORAL_WIRE_CAPACITY + 2];
        size_t len = 0;
        sqli_status st = sqli_datetime_encode_wire(val, qualifier, bytes, capacity, &len);
        if (st == SQLI_OK) {
            __CPROVER_assert(len <= capacity && len <= SQLI_TEMPORAL_WIRE_CAPACITY,
                             "datetime wire length must fit capacity");
        }
    }
    sqli_datetime_destroy(val);
}

void harness_interval_decode_wire(void)
{
    uint16_t qualifier;
    size_t length;
    __CPROVER_assume(length <= SQLI_TEMPORAL_WIRE_CAPACITY + 2);
    uint8_t bytes[SQLI_TEMPORAL_WIRE_CAPACITY + 2];

    sqli_interval_t *out = NULL;
    if (sqli_interval_create(&out) != SQLI_OK)
        return;

    (void)sqli_interval_decode_wire(bytes, length, qualifier, out);
    sqli_interval_destroy(out);
}

void harness_interval_encode_wire(void)
{
    uint16_t qualifier;
    size_t capacity;
    __CPROVER_assume(capacity <= SQLI_TEMPORAL_WIRE_CAPACITY + 2);

    sqli_interval_parts_t parts;
    sqli_interval_t *val = NULL;
    if (sqli_interval_create(&val) != SQLI_OK)
        return;

    if (sqli_interval_set_parts(val, &parts) == SQLI_OK) {
        uint8_t bytes[SQLI_TEMPORAL_WIRE_CAPACITY + 2];
        size_t len = 0;
        sqli_status st = sqli_interval_encode_wire(val, qualifier, bytes, capacity, &len);
        if (st == SQLI_OK) {
            __CPROVER_assert(len <= capacity && len <= SQLI_TEMPORAL_WIRE_CAPACITY,
                             "interval wire length must fit capacity");
        }
    }
    sqli_interval_destroy(val);
}
