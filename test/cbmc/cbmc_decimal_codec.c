/*
 * CBMC harnesses for src/sqli_decimal_codec.c:
 *   - sqli_decimal_wire_size
 *   - sqli_decimal_decode_wire
 *   - sqli_decimal_encode_wire
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "libsqli/sqli_decimal.h"
#include "sqli_decimal_codec.h"

void harness_decimal_wire_size(void)
{
    uint16_t descriptor;
    size_t width = 0;
    sqli_status st = sqli_decimal_wire_size(descriptor, &width);
    if (st == SQLI_OK) {
        __CPROVER_assert(width >= 2, "valid decimal wire width >= 2");
        __CPROVER_assert(width <= SQLI_DECIMAL_WIRE_CAPACITY,
                         "valid decimal wire width <= SQLI_DECIMAL_WIRE_CAPACITY");
    }
}

void harness_decimal_decode_wire(void)
{
    uint16_t descriptor;
    size_t length;
    __CPROVER_assume(length <= SQLI_DECIMAL_WIRE_CAPACITY + 2);

    uint8_t bytes[SQLI_DECIMAL_WIRE_CAPACITY + 2];
    sqli_decimal_t *out = NULL;
    if (sqli_decimal_create(&out) != SQLI_OK)
        return;

    (void)sqli_decimal_decode_wire(bytes, length, descriptor, out);
    sqli_decimal_destroy(out);
}

void harness_decimal_encode_wire(void)
{
    uint16_t descriptor;
    size_t capacity;
    __CPROVER_assume(capacity <= SQLI_DECIMAL_WIRE_CAPACITY + 2);

    uint32_t limbs[2];
    size_t limb_count;
    __CPROVER_assume(limb_count <= 2);

    int32_t scale;
    bool negative;
    bool is_null;

    sqli_decimal_t *val = NULL;
    if (sqli_decimal_create(&val) != SQLI_OK)
        return;

    sqli_decimal_parts_t parts = {
        .limbs = limbs,
        .limb_count = limb_count,
        .scale = scale,
        .negative = negative,
        .is_null = is_null
    };
    if (sqli_decimal_set_parts(val, &parts) == SQLI_OK) {
        uint8_t bytes[SQLI_DECIMAL_WIRE_CAPACITY + 2];
        size_t length = 0;
        sqli_status st = sqli_decimal_encode_wire(val, descriptor, bytes, capacity, &length);
        if (st == SQLI_OK) {
            __CPROVER_assert(length <= capacity, "encoded length must fit capacity");
            __CPROVER_assert(length <= SQLI_DECIMAL_WIRE_CAPACITY,
                             "encoded length must fit wire capacity");
        }
    }

    sqli_decimal_destroy(val);
}
