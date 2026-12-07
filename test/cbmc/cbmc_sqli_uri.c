/*
 * CBMC harnesses for URI parsing helpers in src/sqli_uri.c:
 *   - url_decode
 *   - copy_range
 *   - parse_uri_components
 *   - detect_protocol
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Replace glibc locale-table ctype macros and strstr/strtol with pure ASCII models for CBMC. */
#include <ctype.h>
#undef isxdigit
#undef isalpha
#undef isalnum
#define isxdigit cbmc_isxdigit
#define isalpha cbmc_isalpha
#define isalnum cbmc_isalnum
#define strstr cbmc_strstr
#define strtol cbmc_strtol
#define memchr cbmc_memchr

static void *cbmc_memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = (const unsigned char *)s;
    unsigned char target = (unsigned char)c;
    for (size_t i = 0; i < n; i++) {
        if (p[i] == target)
            return (void *)(p + i);
    }
    return NULL;
}

static int cbmc_isxdigit(int c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int cbmc_isalpha(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int cbmc_isalnum(int c)
{
    return cbmc_isalpha(c) || (c >= '0' && c <= '9');
}

static char *cbmc_strstr(const char *haystack, const char *needle)
{
    size_t nlen = strlen(needle);
    if (nlen == 0)
        return (char *)haystack;
    for (const char *p = haystack; *p != '\0'; p++) {
        size_t i = 0;
        while (i < nlen && p[i] == needle[i])
            i++;
        if (i == nlen)
            return (char *)p;
    }
    return NULL;
}

static long cbmc_strtol(const char *nptr, char **endptr, int base)
{
    (void)endptr;
    (void)base;
    long v = 0;
    for (size_t i = 0; i < 2 && nptr[i] != '\0'; i++) {
        char c = nptr[i];
        int d = 0;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = 10 + (c - 'a');
        else if (c >= 'A' && c <= 'F') d = 10 + (c - 'A');
        v = v * 16 + d;
    }
    return v;
}

#include "sqli_uri.c"

void harness_uri_url_decode(void)
{
    char src[16];
    src[15] = '\0';
    size_t dst_sz;
    __CPROVER_assume(dst_sz <= 16);
    char dst[16];

    url_decode(src, dst, dst_sz);
    if (dst_sz > 0) {
        size_t len = strlen(dst);
        __CPROVER_assert(len < dst_sz, "url_decode output must be NUL-terminated within dst_sz");
    }
}

void harness_uri_parse_components(void)
{
    char uri[24];
    uri[23] = '\0';
    uri_components_t comps;

    if (parse_uri_components(uri, &comps)) {
        size_t ulen = strlen(uri);
        __CPROVER_assert(comps.scheme != NULL && comps.scheme_len > 0,
                         "valid URI must have non-empty scheme");
        __CPROVER_assert(comps.scheme >= uri && comps.scheme <= uri + ulen,
                         "scheme pointer within uri");
        __CPROVER_assert(comps.scheme_len <= (size_t)((uri + ulen) - comps.scheme),
                         "scheme_len within uri");
        if (comps.host != NULL) {
            __CPROVER_assert(comps.host >= uri && comps.host <= uri + ulen,
                             "host pointer within uri");
            __CPROVER_assert(comps.host_len <= (size_t)((uri + ulen) - comps.host),
                             "host_len within uri");
        }
        if (comps.query != NULL) {
            __CPROVER_assert(comps.query >= uri && comps.query <= uri + ulen,
                             "query pointer within uri");
            __CPROVER_assert(comps.query_len <= (size_t)((uri + ulen) - comps.query),
                             "query_len within uri");
        }
        (void)detect_protocol(comps.scheme, comps.scheme_len);
    }
}

void harness_uri_copy_range(void)
{
    char src[16];
    size_t len;
    __CPROVER_assume(len <= sizeof(src));
    size_t dst_sz;
    __CPROVER_assume(dst_sz <= 16);
    char dst[16];

    copy_range(src, len, dst, dst_sz);
    if (dst_sz > 0) {
        size_t out_len = strlen(dst);
        __CPROVER_assert(out_len < dst_sz, "copy_range must NUL-terminate within dst_sz");
    }
}
