/*
 * CBMC harness for estimate_bind_msg_size vs build_bind_msg in src/sqli_prepare.c.
 * Verifies the security invariant: build_bind_msg never writes past estimate_bind_msg_size.
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "sqli_internal.h"

/* Stub charset conversion so CBMC models worst-case expansion without iconv/I/O. */
#define sqli_conn_encode_client_to_db cbmc_encode_client_to_db

static sqli_status cbmc_encode_client_to_db(struct sqli_conn *conn, const char *src,
                                            uint8_t **out_buf, size_t *out_len)
{
    (void)conn;
    if (src == NULL || out_buf == NULL || out_len == NULL)
        return SQLI_INVALID_STATE;
    size_t slen = strlen(src);
    /* Model up to 4x charset expansion (well within the 8x+32 estimate). */
    size_t elen;
    __CPROVER_assume(elen <= slen * 4u);
    uint8_t *buf = malloc(elen > 0 ? elen : 1);
    if (buf == NULL)
        return SQLI_ALLOC_FAIL;
    *out_buf = buf;
    *out_len = elen;
    return SQLI_OK;
}

#include "sqli_prepare.c"

void harness_prepare_bind_msg_size(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));

    sqli_stmt_t stmt;
    memset(&stmt, 0, sizeof(stmt));
    stmt.conn = &conn;
    stmt.stmt_id = 7;
    stmt.param_count = 1;

    sqli_bound_param param;
    memset(&param, 0, sizeof(param));

    uint8_t server_type;
    bool use_server_type;
    if (use_server_type) {
        stmt.param_server_types = &server_type;
        stmt.param_server_type_count = 1;
    }

    bool is_null;
    bool include_eot;
    param.is_null = is_null;

    char sval[8];
    sval[7] = '\0';
    uint8_t bval[12];
    size_t blen;
    __CPROVER_assume(blen <= sizeof(bval));

    unsigned kind;
    __CPROVER_assume(kind <= 9);
    switch (kind) {
    case 0:
        param.type = SQLI_BIND_INT;
        break;
    case 1:
        param.type = SQLI_BIND_BIGINT;
        break;
    case 2:
        param.type = SQLI_BIND_FLOAT;
        break;
    case 3:
        param.type = SQLI_BIND_STRING;
        param.sval = sval;
        break;
    case 4:
        param.type = SQLI_BIND_DATE;
        break;
    case 5:
        param.type = SQLI_BIND_BYTES;
        param.bval = bval;
        param.blen = blen;
        break;
    case 6:
        param.type = SQLI_BIND_SBLOB;
        param.bval = bval;
        param.blen = blen;
        break;
    case 7:
        param.type = SQLI_BIND_DECIMAL;
        __CPROVER_assume(param.native_length >= 1 &&
                         param.native_length <= SQLI_DECIMAL_WIRE_CAPACITY);
        break;
    case 8:
        param.type = SQLI_BIND_DATETIME;
        __CPROVER_assume(param.native_length >= 1 &&
                         param.native_length <= SQLI_TEMPORAL_WIRE_CAPACITY);
        break;
    default:
        param.type = SQLI_BIND_INTERVAL;
        __CPROVER_assume(param.native_length >= 1 &&
                         param.native_length <= SQLI_TEMPORAL_WIRE_CAPACITY);
        break;
    }

    size_t est = estimate_bind_msg_size(&stmt, &param, include_eot);
    __CPROVER_assume(est <= 256);
    uint8_t buf[256];

    size_t written = build_bind_msg(&stmt, &param, buf, include_eot);
    __CPROVER_assert(written <= est, "build_bind_msg must never exceed estimate_bind_msg_size");
}
