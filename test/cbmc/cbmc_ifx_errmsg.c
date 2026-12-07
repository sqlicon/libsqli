/*
 * CBMC harnesses for src/ifx_errmsg.c:
 *   - sqli_error_message_lookup (arbitrary int32_t code including INT32_MIN)
 *   - ifx_errmsg_get (NULL buffer and zero buffer size)
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ifx_errmsg.h"
#include "libsqli/sqli.h"

typedef struct {
    int32_t code;
    uint32_t offset;
} ifx_code_entry_t;

/* Compact representative catalog matching the schema in src/ifx_errmsg_data.c. */
const unsigned char ifx_dict_blob[] =
    "table\0"       /* idx 0 (tier1 0x81) */
    "not found\0"   /* idx 1 (tier1 0x82) */
    "extended\0";   /* idx 127 (tier2 0x80 0x00) */

const uint16_t ifx_dict_offsets[129] = {
    [0] = 0,
    [1] = 6,
    [127] = 16,
    [128] = 0
};
const size_t ifx_dict_count = 128;

const unsigned char ifx_msg_blob[] = {
    /* offset 0: code -206 -> "table not found." */
    0x81, ' ', 0x82, '.', 0x00,
    /* offset 5: code -100 -> "extended" */
    0x80, 0x00, 0x00,
    /* offset 8: code 107 -> "locked" */
    'l', 'o', 'c', 'k', 'e', 'd', 0x00,
    /* offset 15: code 1 -> "" (empty) */
    0x00
};

const ifx_code_entry_t ifx_code_table[] = {
    { -206, 0 },
    { -100, 5 },
    { 1, 15 },
    { 107, 8 }
};
const size_t ifx_code_table_count = sizeof(ifx_code_table) / sizeof(ifx_code_table[0]);

void harness_errmsg_lookup(void)
{
    int32_t code;
    size_t outsz;
    __CPROVER_assume(outsz <= 64);

    char buf[64];
    int rc = sqli_error_message_lookup(code, buf, outsz);
    if (rc >= 0) {
        __CPROVER_assert((size_t)rc < outsz, "returned length must fit in outsz with NUL");
        __CPROVER_assert(buf[rc] == '\0', "output must be NUL-terminated");
    }
}

void harness_errmsg_get_null_out(void)
{
    int rc = ifx_errmsg_get(-206, NULL, 32);
    __CPROVER_assert(rc == -2, "NULL out must return -2 safely");
}

void harness_errmsg_get_zero_outsz(void)
{
    char buf[4];
    int rc = ifx_errmsg_get(1, buf, 0);
    __CPROVER_assert(rc == -2, "outsz == 0 must return -2");
}
