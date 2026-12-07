/*
 * CBMC harness for local buffered scroll cursor navigation in src/sqli_result.c:
 *   - sqli_result_first, sqli_result_last, sqli_result_absolute,
 *     sqli_result_relative, sqli_result_previous, sqli_result_next,
 *     sqli_result_row_number
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sqli_internal.h"

void harness_scroll_navigation(void)
{
    uint8_t row0[4] = {0, 0, 0, 1};
    uint8_t row1[4] = {0, 0, 0, 2};
    uint8_t row2[4] = {0, 0, 0, 3};
    uint8_t *rows[3] = {row0, row1, row2};
    size_t row_lens[3] = {4, 4, 4};

    sqli_column_info col;
    memset(&col, 0, sizeof(col));
    col.type = SQLI_TYPE_INT;
    col.col_start_pos = 0;

    sqli_result_t res;
    memset(&res, 0, sizeof(res));
    int n_rows;
    __CPROVER_assume(n_rows >= 0 && n_rows <= 3);
    res.columns = &col;
    res.column_count = 1;
    res.rows = rows;
    res.row_lens = row_lens;
    res.row_count = n_rows;
    res.cursor = -1;
    res.current_row = -1;
    res.at_before_first = true;
    res.at_after_last = false;
    res.absolute_row_num = 0;

    /* Run 3 arbitrary navigation operations in sequence and verify state invariants. */
    for (int step = 0; step < 3; step++) {
        unsigned op;
        __CPROVER_assume(op <= 5);
        int arg;
        bool ok = false;

        switch (op) {
        case 0: ok = sqli_result_first(&res); break;
        case 1: ok = sqli_result_last(&res); break;
        case 2: ok = sqli_result_absolute(&res, arg); break;
        case 3: ok = sqli_result_relative(&res, arg); break;
        case 4: ok = sqli_result_previous(&res); break;
        default: ok = sqli_result_next(&res); break;
        }

        int rn = sqli_result_row_number(&res);
        if (ok) {
            __CPROVER_assert(rn >= 1 && rn <= n_rows, "positioned row number must be in 1..row_count");
            __CPROVER_assert(res.cursor == rn - 1, "cursor must match 0-based row number");
            __CPROVER_assert(!res.at_before_first && !res.at_after_last,
                             "positioned row cannot be before-first or after-last");
        } else {
            __CPROVER_assert(rn == 0 || (op == 2 && arg <= 0),
                             "unpositioned cursor must report row number 0 (unless absolute(<=0) no-op)");
        }
    }
}
