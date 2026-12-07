/*
 * CBMC harnesses for sqli_tuple_locate_column in src/sqli_result.c.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sqli_internal.h"
#include "sqli_result_internal.h"

void harness_tuple_locate_column(void)
{
    sqli_column_info col;
    size_t tuple_len;
    __CPROVER_assume(tuple_len <= 128);
    uint8_t tuple_buf[128];

    size_t data_start = 0;
    size_t data_len = 0;
    size_t span = 0;

    sqli_status rc = sqli_tuple_locate_column(&col, tuple_buf, tuple_len,
                                              &data_start, &data_len, &span);
    if (rc == SQLI_OK) {
        size_t base = (size_t)col.col_start_pos;
        __CPROVER_assert(base < tuple_len, "base must be within tuple_len");
        __CPROVER_assert(data_start >= base, "data_start must be >= base");
        __CPROVER_assert(data_start <= tuple_len, "data_start must be <= tuple_len");
        __CPROVER_assert(data_len <= tuple_len - data_start,
                         "data slice must fit within tuple_buf");
        __CPROVER_assert(span > 0, "span must be > 0 so row cache advances");
        __CPROVER_assert(span <= tuple_len - base,
                         "span must not exceed remaining tuple_len");
        __CPROVER_assert((data_start - base) + data_len <= span,
                         "data slice must fit within span");
    }
}

void harness_tuple_locate_column_nulls(void)
{
    sqli_column_info col;
    uint8_t buf[16];
    size_t ds = 0, dl = 0, sp = 0;

    bool null_col, null_buf, null_ds, null_dl, null_sp;
    __CPROVER_assume(null_col || null_buf || null_ds || null_dl || null_sp);

    sqli_status rc = sqli_tuple_locate_column(
        null_col ? NULL : &col,
        null_buf ? NULL : buf,
        sizeof(buf),
        null_ds ? NULL : &ds,
        null_dl ? NULL : &dl,
        null_sp ? NULL : &sp);
    __CPROVER_assert(rc == SQLI_INVALID_STATE, "NULL argument must return SQLI_INVALID_STATE");
}
