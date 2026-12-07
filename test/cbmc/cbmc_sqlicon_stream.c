/*
 * CBMC harnesses for tools/sqlicon_stream.c:
 *   - find_statement_terminator
 *   - append_text
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "sqlicon_stream.c"

void harness_stream_find_terminator(void)
{
    char sql[20];
    sql[19] = '\0';

    char *semi = find_statement_terminator(sql);
    if (semi != NULL) {
        size_t len = strlen(sql);
        __CPROVER_assert(semi >= sql && semi < sql + len,
                         "terminator pointer must lie within sql string");
        __CPROVER_assert(*semi == ';', "terminator must point to ';'");
    }
}

void harness_stream_append_text_overflow(void)
{
    char *buf = NULL;
    size_t len;
    size_t cap = 0;
    size_t src_len;
    char dummy[4] = "abc";

    /* Test exact overflow boundary: src_len == SIZE_MAX or len + src_len + 1 wraps. */
    __CPROVER_assume(src_len == SIZE_MAX || len > SIZE_MAX - src_len - 1);

    int rc = append_text(&buf, &len, &cap, dummy, src_len);
    __CPROVER_assert(rc == -1, "overflowing append_text must return -1");
    free(buf);
}
