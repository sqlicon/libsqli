/*
 * CBMC harness for src/sqli_decimal.c:
 *   - sqli_decimal_parse (arbitrary untrusted text)
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "libsqli/sqli_decimal.h"

void harness_decimal_parse(void)
{
    char text[16];
    size_t len;
    __CPROVER_assume(len <= sizeof(text));
    bool is_null;

    sqli_decimal_t *d = NULL;
    if (sqli_decimal_create(&d) != SQLI_OK)
        return;

    (void)sqli_decimal_parse(d, text, len, is_null);
    sqli_decimal_destroy(d);
}
