/*
 * CBMC harnesses for src/sqli_wire.c:
 *   - sqli_pad_even
 *   - sqli_wire_encode_sl_header & sqli_wire_decode_sl_header roundtrip
 *   - sqli_asc_encode_string & sqli_asc_encode_string_padded
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sqli_internal.h"

size_t sqli_asc_encode_string(uint8_t *buf, size_t buf_size, const char *s);
size_t sqli_asc_encode_string_padded(uint8_t *buf, size_t buf_size, const char *s);

void harness_wire_sl_header_roundtrip(void)
{
    uint16_t pdu_size, sl_opts;
    uint8_t sl_type, sl_attr;
    size_t buf_size;
    __CPROVER_assume(buf_size <= 16);
    uint8_t buf[16];

    size_t n = sqli_wire_encode_sl_header(buf, buf_size, pdu_size, sl_type, sl_attr, sl_opts);
    __CPROVER_assert(n <= buf_size, "encoded SL header must fit buf_size");
    if (buf_size < SQLI_SL_HEADER_SIZE) {
        __CPROVER_assert(n == 0, "small buffer must return 0");
    } else {
        __CPROVER_assert(n == SQLI_SL_HEADER_SIZE, "SL header must be 6 bytes");
        uint16_t d_pdu = 0, d_opts = 0;
        uint8_t d_type = 0, d_attr = 0;
        sqli_status rc = sqli_wire_decode_sl_header(buf, n, &d_pdu, &d_type, &d_attr, &d_opts);
        __CPROVER_assert(rc == SQLI_OK, "encoded SL header must decode");
        __CPROVER_assert(d_pdu == pdu_size && d_type == sl_type &&
                         d_attr == sl_attr && d_opts == sl_opts,
                         "SL header roundtrip must preserve all fields");
    }
}

void harness_wire_asc_encode_string(void)
{
    char s[16];
    s[15] = '\0';

    size_t buf_size;
    __CPROVER_assume(buf_size <= 24);
    uint8_t buf[24];

    size_t n1 = sqli_asc_encode_string(buf, buf_size, s);
    __CPROVER_assert(n1 <= buf_size, "asc_encode_string must fit buf_size");

    size_t n2 = sqli_asc_encode_string_padded(buf, buf_size, s);
    __CPROVER_assert(n2 <= buf_size, "asc_encode_string_padded must fit buf_size");
    __CPROVER_assert((n2 & 1u) == 0, "asc_encode_string_padded length must be even");
}

void harness_wire_pad_even(void)
{
    size_t n;
    size_t padded = sqli_pad_even(n);
    __CPROVER_assert((padded & 1u) == 0, "padded value must be even");
    if (n <= SIZE_MAX - 1) {
        __CPROVER_assert(padded >= n && padded - n <= 1, "pad_even adds 0 or 1");
    }
}
