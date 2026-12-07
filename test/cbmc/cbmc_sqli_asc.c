/*
 * CBMC harnesses for src/sqli_asc.c:
 *   - sqli_b64_encode
 *   - sqli_asc_encode_conreq (bounds + NULL connection)
 *   - sqli_asc_encode_ipc_preamble (bounds + NULL connection)
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Stub POSIX/OS calls used inside sqli_asc.c so CBMC stays fast and self-contained. */
#define getpid cbmc_getpid
#define gethostname cbmc_gethostname
#define getcwd cbmc_getcwd
#define getenv cbmc_getenv
#define access cbmc_access
#define readlink cbmc_readlink
#define realpath cbmc_realpath
#define snprintf cbmc_snprintf
#define strnlen cbmc_strnlen

static size_t cbmc_strnlen(const char *s, size_t maxlen)
{
    size_t i = 0;
    while (i < maxlen && s[i] != '\0')
        i++;
    return i;
}

static int cbmc_getpid(void)
{
    return 1234;
}

static int cbmc_gethostname(char *name, size_t len)
{
    if (name == NULL || len < 10)
        return -1;
    memcpy(name, "localhost", 10);
    return 0;
}

static char *cbmc_getcwd(char *buf, size_t size)
{
    if (buf == NULL || size < 2)
        return NULL;
    buf[0] = '/';
    buf[1] = '\0';
    return buf;
}

static char *cbmc_getenv(const char *name)
{
    (void)name;
    return NULL;
}

static int cbmc_access(const char *pathname, int mode)
{
    (void)pathname;
    (void)mode;
    return -1;
}

static ssize_t cbmc_readlink(const char *pathname, char *buf, size_t bufsiz)
{
    (void)pathname;
    if (buf == NULL || bufsiz < 8)
        return -1;
    memcpy(buf, "/sqlicon", 8);
    return 8;
}

static char *cbmc_realpath(const char *path, char *resolved_path)
{
    (void)path;
    (void)resolved_path;
    return NULL;
}

static int cbmc_snprintf(char *str, size_t size, const char *fmt, ...)
{
    (void)fmt;
    unsigned int req;
    __CPROVER_assume(req <= 128);
    if (size > 0 && str != NULL) {
        size_t w = (req < size - 1) ? req : (size - 1);
        if (w > 0) {
            str[0] = 'x';
            str[w - 1] = 'x';
        }
        str[w] = '\0';
    }
    return (int)req;
}

#include "sqli_asc.c"

void harness_b64_encode(void)
{
    size_t src_len;
    size_t dst_size;
    __CPROVER_assume(src_len <= 16);
    __CPROVER_assume(dst_size <= 32);

    uint8_t src[16];
    char dst[32];

    size_t out = sqli_b64_encode(src, src_len, dst, dst_size);
    __CPROVER_assert(out <= dst_size, "b64 output must not exceed dst_size");
}

void harness_encode_conreq_bounds(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.username = "u";
    conn.password = "p";
    conn.server = "srv";
    conn.client_locale = "en_US.utf8";
    conn.db_locale = "en_US.8859-1";

    uint8_t buf[512];
    size_t buf_size;
    __CPROVER_assume(buf_size <= sizeof(buf));
    size_t written = sqli_asc_encode_conreq(&conn, buf, buf_size, "tlitcp");
    __CPROVER_assert(written <= buf_size, "conreq written must not exceed buf_size");
}

void harness_encode_conreq_null_conn(void)
{
    uint8_t buf[512];
    size_t written = sqli_asc_encode_conreq(NULL, buf, sizeof(buf), "tlitcp");
    __CPROVER_assert(written == 0, "NULL conn should return 0");
}

void harness_encode_ipc_preamble(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.username = "informix";
    conn.server = "ol_test";
    conn.client_locale = "en_US.utf8";
    conn.db_locale = "en_US.8859-1";

    uint8_t buf[600];
    size_t buf_size;
    __CPROVER_assume(buf_size >= 512 && buf_size <= sizeof(buf));
    size_t written = sqli_asc_encode_ipc_preamble(&conn, buf, buf_size, "ipcstr");
    __CPROVER_assert(written <= buf_size, "ipc preamble written must not exceed buf_size");
}

void harness_encode_ipc_preamble_null_conn(void)
{
    uint8_t buf[1024];
    size_t written = sqli_asc_encode_ipc_preamble(NULL, buf, sizeof(buf), "ipcstr");
    __CPROVER_assert(written == 0, "NULL conn should return 0");
}
