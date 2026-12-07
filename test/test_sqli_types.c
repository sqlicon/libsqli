#include "scalar_assertions.h"
#include "sqli_legacy_types.h"
#include "sqli_result_internal.h"
/*
 * Phase 4 unit tests for type encoding and prepared statements.
 *
 * Tests DATE/DATETIME/DECIMAL encoding, row extraction, and column accessors.
 */

#include "sqli_sblob_internal.h"
#include "libsqli/sqli_temporal.h"
#include "libsqli/sqli_decimal.h"
#include "temporal_result_test.h"
#include "libsqli/sqli_sblob.h"
#include "unity.h"
#include "libsqli/sqli.h"
#include "sqli_internal.h"

/* Declare sqli_decode_decimal for tests */
int sqli_decode_decimal(const uint8_t *buf, size_t buf_size,
                        uint8_t precision, uint8_t *scale,
                        int *negative, uint8_t *digits);

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/time.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

static uint64_t tv_now_ms(void);

void test_charset_resolve_locale_gls_utf8(void)
{
    sqli_charset_spec spec;

    TEST_ASSERT_TRUE(sqli_charset_resolve_locale("en_US.57372", &spec));
    TEST_ASSERT_EQUAL_STRING("UTF-8", spec.canonical_name);
    TEST_ASSERT_EQUAL_STRING("UTF-8", spec.iconv_name);
    TEST_ASSERT_EQUAL_UINT32(65001u, spec.windows_codepage);
    TEST_ASSERT_EQUAL_INT(57372, spec.gls_csid);
}

void test_charset_resolve_locale_gls_iso_8859_1(void)
{
    sqli_charset_spec spec;

    TEST_ASSERT_TRUE(sqli_charset_resolve_locale("en_US.819", &spec));
    TEST_ASSERT_EQUAL_STRING("ISO-8859-1", spec.canonical_name);
    TEST_ASSERT_EQUAL_STRING("ISO-8859-1", spec.iconv_name);
    TEST_ASSERT_EQUAL_UINT32(28591u, spec.windows_codepage);
    TEST_ASSERT_EQUAL_INT(819, spec.gls_csid);
}

void test_charset_resolve_locale_numeric_cp1252(void)
{
    sqli_charset_spec spec;

    TEST_ASSERT_TRUE(sqli_charset_resolve_locale("de_DE.1252", &spec));
    TEST_ASSERT_EQUAL_STRING("CP1252", spec.canonical_name);
    TEST_ASSERT_EQUAL_STRING("CP1252", spec.iconv_name);
    TEST_ASSERT_EQUAL_UINT32(1252u, spec.windows_codepage);
    TEST_ASSERT_EQUAL_INT(1252, spec.gls_csid);
}

/* ----------------------------------------------------------------
 * DATE encoding/decoding tests
 * ---------------------------------------------------------------- */

void test_encode_decode_date_epoch(void)
{
    /* Day 0 = Informix epoch (1899-12-30) */
    int32_t encoded = sqli_encode_date(0);
    TEST_ASSERT_EQUAL_INT32(0, encoded);
    TEST_ASSERT_EQUAL_INT32(0, sqli_decode_date(encoded));
}

void test_encode_decode_date_positive(void)
{
    /* 2024-01-01 is approximately 18756 days after 1899-12-30 */
    int32_t days = 18756;
    int32_t encoded = sqli_encode_date(days);
    TEST_ASSERT_EQUAL_INT32(days, sqli_decode_date(encoded));
}

void test_encode_decode_date_negative(void)
{
    /* Before epoch: negative days */
    int32_t days = -10;
    int32_t encoded = sqli_encode_date(days);
    TEST_ASSERT_EQUAL_INT32(days, sqli_decode_date(encoded));
}

/* ----------------------------------------------------------------
 * DATETIME encoding/decoding tests (spec §7.5 — BCD decimal format)
 * ---------------------------------------------------------------- */

void test_encode_decode_datetime_full(void)
{
    uint8_t buf[16];
    size_t n = sqli_encode_datetime(2024, 6, 15, 14, 30, 45, 0, buf, sizeof(buf));
    TEST_ASSERT_GREATER_THAN(0, n);

    int year, month, day, hour, minute, second;
    unsigned int frac;
    sqli_decode_datetime(buf, n, &year, &month, &day,
                         &hour, &minute, &second, &frac);

    TEST_ASSERT_EQUAL_INT(2024, year);
    TEST_ASSERT_EQUAL_INT(6, month);
    TEST_ASSERT_EQUAL_INT(15, day);
    TEST_ASSERT_EQUAL_INT(14, hour);
    TEST_ASSERT_EQUAL_INT(30, minute);
    TEST_ASSERT_EQUAL_INT(45, second);
}

void test_encode_decode_datetime_exact_year(void)
{
    uint8_t buf[16];
    size_t n = sqli_encode_datetime(1970, 1, 1, 0, 0, 0, 0, buf, sizeof(buf));
    TEST_ASSERT_GREATER_THAN(0, n);

    int year, month, day, hour, minute, second;
    unsigned int frac;
    sqli_decode_datetime(buf, n, &year, &month, &day,
                         &hour, &minute, &second, &frac);

    TEST_ASSERT_EQUAL_INT(1970, year);
    TEST_ASSERT_EQUAL_INT(1, month);
    TEST_ASSERT_EQUAL_INT(1, day);
    TEST_ASSERT_EQUAL_INT(0, hour);
    TEST_ASSERT_EQUAL_INT(0, minute);
    TEST_ASSERT_EQUAL_INT(0, second);
}

void test_encode_decode_datetime_time_only(void)
{
    /* hour=12, others 0 — check hour is preserved */
    uint8_t buf[16];
    size_t n = sqli_encode_datetime(1970, 1, 1, 12, 0, 0, 0, buf, sizeof(buf));
    TEST_ASSERT_GREATER_THAN(0, n);

    int year, month, day, hour, minute, second;
    unsigned int frac;
    sqli_decode_datetime(buf, n, &year, &month, &day,
                         &hour, &minute, &second, &frac);

    TEST_ASSERT_EQUAL_INT(12, hour);
    TEST_ASSERT_EQUAL_INT(0, minute);
    TEST_ASSERT_EQUAL_INT(0, second);
}

void test_encode_decode_datetime_null_ptrs(void)
{
    int year, month, day, hour, minute, second;
    unsigned int frac;

    /* NULL buf should return defaults */
    sqli_decode_datetime(NULL, 0, &year, &month, &day,
                         &hour, &minute, &second, &frac);
    TEST_ASSERT_EQUAL_INT(1970, year);
    TEST_ASSERT_EQUAL_INT(1, month);
    TEST_ASSERT_EQUAL_INT(1, day);
    TEST_ASSERT_EQUAL_INT(0, hour);
    TEST_ASSERT_EQUAL_INT(0, minute);
    TEST_ASSERT_EQUAL_INT(0, second);
}

void test_encode_decode_datetime_boundaries(void)
{
    uint8_t buf[16];
    size_t n = sqli_encode_datetime(9999, 12, 31, 23, 59, 59, 0, buf, sizeof(buf));
    TEST_ASSERT_GREATER_THAN(0, n);

    int year, month, day, hour, minute, second;
    unsigned int frac;
    sqli_decode_datetime(buf, n, &year, &month, &day,
                         &hour, &minute, &second, &frac);
    TEST_ASSERT_EQUAL_INT(9999, year);
    TEST_ASSERT_EQUAL_INT(12, month);
    TEST_ASSERT_EQUAL_INT(31, day);
    TEST_ASSERT_EQUAL_INT(23, hour);
    TEST_ASSERT_EQUAL_INT(59, minute);
    TEST_ASSERT_EQUAL_INT(59, second);
}

/* ----------------------------------------------------------------
 * DECIMAL encoding/decoding tests
 * ---------------------------------------------------------------- */

void test_encode_decimal_positive(void)
{
    uint8_t buf[32];
    uint8_t digits[5] = {1, 2, 3, 4, 5};

    /* 123.45 -> precision=5, scale=2, negative=0 */
    /* exp=(5-2)-1=2; exp_byte=((2+64)&0x7F)|0x80=0xC2; bcd_len=3; total=6 */
    size_t n = sqli_encode_decimal(buf, sizeof(buf), 5, 2, 0, digits);
    TEST_ASSERT_EQUAL_INT(6, n);
    TEST_ASSERT_EQUAL_UINT8(0, buf[0]);    /* high byte of 2-byte length */
    TEST_ASSERT_EQUAL_UINT8(0xC2, buf[2]); /* exponent byte: exp=2, positive */
    TEST_ASSERT_EQUAL_UINT8(0x12, buf[3]); /* BCD: digits 1,2 */
    TEST_ASSERT_EQUAL_UINT8(0x34, buf[4]); /* BCD: digits 3,4 */
    TEST_ASSERT_EQUAL_UINT8(0x50, buf[5]); /* BCD: digit 5, padded */
}

void test_encode_decimal_negative(void)
{
    uint8_t buf[32];
    uint8_t digits[4] = {9, 8, 7, 6};

    /* -98.76 -> precision=4, scale=2, negative=1 */
    /* exp=(4-2)-1=1; exp_byte=((1+64)&0x7F)|0x00=0x41; bcd_len=2; total=5 */
    size_t n = sqli_encode_decimal(buf, sizeof(buf), 4, 2, 1, digits);
    TEST_ASSERT_EQUAL_INT(5, n);
    TEST_ASSERT_EQUAL_UINT8(0x41, buf[2]); /* exponent byte: exp=1, negative */
}

void test_encode_decimal_null_buf(void)
{
    uint8_t digits[4] = {1, 2, 3, 4};
    size_t n = sqli_encode_decimal(NULL, 0, 4, 2, 0, digits);
    TEST_ASSERT_EQUAL_INT(0, n);
}

void test_encode_decimal_too_small_buf(void)
{
    uint8_t buf[1];
    uint8_t digits[4] = {1, 2, 3, 4};
    size_t n = sqli_encode_decimal(buf, 1, 4, 2, 0, digits);
    TEST_ASSERT_EQUAL_INT(0, n);
}

void test_encode_decimal_invalid_precision(void)
{
    uint8_t buf[32];
    uint8_t digits[4] = {1, 2, 3, 4};

    TEST_ASSERT_EQUAL_INT(0, sqli_encode_decimal(buf, sizeof(buf), 0, 0, 0, digits));
    TEST_ASSERT_EQUAL_INT(0, sqli_encode_decimal(buf, sizeof(buf), 33, 0, 0, digits));
    TEST_ASSERT_EQUAL_INT(0, sqli_encode_decimal(buf, sizeof(buf), 4, 5, 0, digits));
}

void test_encode_decode_decimal_roundtrip(void)
{
    uint8_t buf[32];
    uint8_t digits[3] = {3, 1, 4};

    /* 3.14 -> precision=3, scale=2 */
    size_t n = sqli_encode_decimal(buf, sizeof(buf), 3, 2, 0, digits);
    TEST_ASSERT_GREATER_THAN(0, n);

    uint8_t scale;
    int negative;
    uint8_t out_digits[15];

    /* Pass precision=3 as input */
    int decoded = sqli_decode_decimal(buf, n, 3, &scale, &negative, out_digits);
    TEST_ASSERT_EQUAL_INT(3, decoded);
    TEST_ASSERT_EQUAL_UINT8(2, scale);
    TEST_ASSERT_EQUAL_INT(0, negative);

    /* Digits should match */
    TEST_ASSERT_EQUAL_UINT8(3, out_digits[0]);
    TEST_ASSERT_EQUAL_UINT8(1, out_digits[1]);
    TEST_ASSERT_EQUAL_UINT8(4, out_digits[2]);
}

void test_decode_decimal_with_precision(void)
{
    uint8_t buf[32];
    uint8_t digits[3] = {3, 1, 4};

    /* 3.14 -> precision=3, scale=2 */
    size_t n = sqli_encode_decimal(buf, sizeof(buf), 3, 2, 0, digits);
    TEST_ASSERT_GREATER_THAN(0, n);

    uint8_t scale;
    int negative;
    uint8_t out_digits[15];

    /* Pass precision=3 as input */
    int decoded = sqli_decode_decimal(buf, n, 3, &scale, &negative, out_digits);
    TEST_ASSERT_EQUAL_INT(3, decoded);
    TEST_ASSERT_EQUAL_UINT8(2, scale);
    TEST_ASSERT_EQUAL_INT(0, negative);
    TEST_ASSERT_EQUAL_UINT8(3, out_digits[0]);
    TEST_ASSERT_EQUAL_UINT8(1, out_digits[1]);
    TEST_ASSERT_EQUAL_UINT8(4, out_digits[2]);
}

/* ----------------------------------------------------------------
 * Row extraction tests
 * ---------------------------------------------------------------- */

void test_extract_int_from_tuple(void)
{
    /* Build a mock tuple: 2 INT columns, values 42 and -7 */
    uint8_t tuple[8];
    /* Column 0: 4 bytes, big-endian */
    tuple[0] = 0; tuple[1] = 0; tuple[2] = 0; tuple[3] = 42;
    /* Column 1: 4 bytes, big-endian (negative: two's complement) */
    tuple[4] = (uint8_t)(-7 >> 24); tuple[5] = (uint8_t)(-7 >> 16);
    tuple[6] = (uint8_t)(-7 >> 8); tuple[7] = (uint8_t)(-7);

    sqli_column_info col;
    memset(&col, 0, sizeof(col));
    col.type = SQLI_TYPE_INT;
    col.col_start_pos = 0;

    uint8_t buf[4];
    size_t len = sizeof(buf);
    sqli_status rc = extract_value_from_tuple(&col, tuple, sizeof(tuple), buf, &len);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, rc);
    TEST_ASSERT_EQUAL_INT(4, len);

    int32_t val = (int32_t)((uint32_t)(buf[0] << 24) | (uint32_t)(buf[1] << 16) |
                            (uint32_t)(buf[2] << 8) | (uint32_t)buf[3]);
    TEST_ASSERT_EQUAL_INT32(42, val);
}

void test_extract_bigint_from_tuple(void)
{
    uint8_t tuple[8];
    memset(tuple, 0, sizeof(tuple));
    tuple[0] = 0x01; tuple[1] = 0x23; tuple[2] = 0x45; tuple[3] = 0x67;
    tuple[4] = 0x89; tuple[5] = 0xAB; tuple[6] = 0xCD; tuple[7] = 0xEF;

    sqli_column_info col;
    memset(&col, 0, sizeof(col));
    col.type = SQLI_TYPE_BIGINT;
    col.col_start_pos = 0;

    uint8_t buf[8];
    size_t len = sizeof(buf);
    sqli_status rc = extract_value_from_tuple(&col, tuple, sizeof(tuple), buf, &len);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, rc);
    TEST_ASSERT_EQUAL_INT(8, len);
    TEST_ASSERT_EQUAL_UINT8(0xEF, buf[7]);
}

void test_extract_float_from_tuple(void)
{
    /* 1.0 in IEEE 754 big-endian */
    uint8_t tuple[8] = {0x3F, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

    sqli_column_info col;
    memset(&col, 0, sizeof(col));
    col.type = SQLI_TYPE_FLOAT;
    col.col_start_pos = 0;

    uint8_t buf[8];
    size_t len = sizeof(buf);
    sqli_status rc = extract_value_from_tuple(&col, tuple, sizeof(tuple), buf, &len);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, rc);
    TEST_ASSERT_EQUAL_INT(8, len);

    /* Verify the value is 1.0 */
    uint8_t native[8];
    for (int i = 0; i < 8; i++)
        native[i] = buf[7 - i];
    double val;
    memcpy(&val, native, 8);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, (float)val);
}

void test_extract_varchar_from_tuple(void)
{
    /* Length-prefixed string: [1B len=4][data="ABCD"] */
    uint8_t tuple[5];
    tuple[0] = 4; /* len = 4 */
    tuple[1] = 'A'; tuple[2] = 'B'; tuple[3] = 'C'; tuple[4] = 'D';

    sqli_column_info col;
    memset(&col, 0, sizeof(col));
    col.type = SQLI_TYPE_VARCHAR;
    col.col_start_pos = 0;

    uint8_t buf[8];
    size_t len = sizeof(buf);
    sqli_status rc = extract_value_from_tuple(&col, tuple, 5, buf, &len);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, rc);
    TEST_ASSERT_EQUAL_INT(4, len);
    TEST_ASSERT_EQUAL_INT(0, memcmp(buf, "ABCD", 4));
}

void test_extract_varchar_null_result(void)
{
    uint8_t buf[4];
    size_t len = sizeof(buf);
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE,
                          extract_value_from_tuple(NULL, NULL, 0, buf, &len));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE,
                          extract_value_from_tuple(NULL, NULL, 0, NULL, &len));
}

/* ----------------------------------------------------------------
 * Column accessor tests
 * ---------------------------------------------------------------- */

void test_column_name_out_of_range(void)
{
    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.column_count = 2;

    TEST_ASSERT_NULL(sqli_result_column_name(&result, (size_t)-1));
    TEST_ASSERT_NULL(sqli_result_column_name(&result, 2));
    TEST_ASSERT_NULL(sqli_result_column_name(NULL, 0));
}

void test_column_type_out_of_range(void)
{
    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.column_count = 2;

    TEST_ASSERT_EQUAL_INT(-1, sqli_result_column_type(&result, (size_t)-1));
    TEST_ASSERT_EQUAL_INT(-1, sqli_result_column_type(&result, 2));
    TEST_ASSERT_EQUAL_INT(-1, sqli_result_column_type(NULL, 0));
}

/* ----------------------------------------------------------------
 * Prepared statement null/safety tests
 * ---------------------------------------------------------------- */

void test_prepare_null_params(void)
{
    sqli_status rc = sqli_prepare(NULL, "SELECT 1", NULL, NULL);
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, rc);

    sqli_stmt_t *stmt = NULL;
    rc = sqli_prepare(NULL, "SELECT 1", NULL, &stmt);
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, rc);
}

void test_prepare_with_retry_null_params(void)
{
    sqli_stmt_t *stmt = NULL;
    sqli_status rc = sqli_prepare_with_retry(NULL, "SELECT 1", 1, NULL, &stmt);
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, rc);
}

void test_prepare_with_retry_retries_on_retryable_error(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.state = SQLI_CONN_READY;
    conn.socket_fd = -1; /* force send failure path in sqli_prepare */

    sqli_stmt_t *stmt = (sqli_stmt_t *)0x1;
    uint64_t t0 = tv_now_ms();
    sqli_status rc = sqli_prepare_with_retry(&conn, "SELECT 1", 1, NULL, &stmt);
    uint64_t t1 = tv_now_ms();

    TEST_ASSERT_EQUAL_INT(SQLI_IO_ERROR, rc);
    TEST_ASSERT_NULL(stmt);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(200, t1 - t0);
}

void test_bind_null_stmt(void)
{
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT, sqli_bind_int(NULL, 0, 42));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT, sqli_bind_int64(NULL, 0, 42));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT, sqli_bind_double(NULL, 0, 1.0));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT, sqli_bind_null(NULL, 0));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT, sqli_bind_null_int(NULL, 0));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT, sqli_bind_null_int64(NULL, 0));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT, sqli_bind_null_double(NULL, 0));
}

void test_execute_null_stmt(void)
{
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_execute(NULL));
}

void test_execute_prepared_lob_streaming_wire_protocol(void)
{
#ifndef _WIN32
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable");

    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.state = SQLI_CONN_READY;
    conn.socket_fd = sv[0];

    sqli_bound_param param;
    memset(&param, 0, sizeof(param));
    uint8_t b[1] = {0x41};
    param.type = SQLI_BIND_BYTES;
    param.bval = b;
    param.blen = sizeof(b);
    param.is_null = false;

    uint8_t param_types[1] = { SQLI_TYPE_BYTE };

    sqli_stmt_t stmt;
    memset(&stmt, 0, sizeof(stmt));
    stmt.conn = &conn;
    stmt.socket_fd = sv[0];
    stmt.stmt_id = 42;
    stmt.param_count = 1;
    stmt.params = &param;
    stmt.param_server_types = param_types;
    stmt.param_server_type_count = 1;

    /* Preload mock server response: SQ_DONE */
    uint8_t mock_resp[] = {
        0, SQLI_SQ_DONE,
        0, 0,              /* warnings */
        0, 0, 0, 1,        /* rows_affected */
        0, 0, 0, 0,        /* rowid */
        0, 0, 0, 0,        /* sqlerrd1 */
        0, SQLI_SQ_EOT
    };
    TEST_ASSERT_EQUAL_INT((int)sizeof(mock_resp),
                          (int)write(sv[1], mock_resp, sizeof(mock_resp)));

    sqli_status rc = sqli_execute(&stmt);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, rc);

    /* Verify wire contains SQ_BBIND (41), SQ_BLOB (39), SQ_EXECUTE (7), and SQ_EOT (12) */
    uint8_t wire[512];
    ssize_t n = read(sv[1], wire, sizeof(wire));
    TEST_ASSERT_GREATER_THAN_INT(0, n);

    int found_bbind = 0, found_blob = 0, found_execute = 0, found_eot = 0;
    for (ssize_t i = 0; i + 1 < n; i++) {
        if (wire[i] == 0 && wire[i+1] == SQLI_SQ_BBIND) found_bbind = 1;
        if (wire[i] == 0 && wire[i+1] == SQLI_SQ_BLOB) found_blob = 1;
        if (wire[i] == 0 && wire[i+1] == SQLI_SQ_EXECUTE) found_execute = 1;
        if (wire[i] == 0 && wire[i+1] == SQLI_SQ_EOT) found_eot = 1;
    }
    TEST_ASSERT_EQUAL_INT(1, found_bbind);
    TEST_ASSERT_EQUAL_INT(1, found_blob);
    TEST_ASSERT_EQUAL_INT(1, found_execute);
    TEST_ASSERT_EQUAL_INT(1, found_eot);

    close(sv[0]);
    close(sv[1]);
#endif
}

void test_sblob_api_null_and_invalid_state(void)
{
    int lofd = -1;
    size_t br = 0, bw = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_open(NULL, "loc", 1, &lofd));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_open_clob(NULL, "loc", 1, &lofd));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_open_query(NULL, "query", &lofd));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_close(NULL, 1));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_close(NULL, -1));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_read(NULL, 1, NULL, 0, &br));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_read_seek(NULL, 1, 0, NULL, 0, &br));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_write(NULL, 1, NULL, 0, &bw));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_result_read_sblob(NULL, 0, NULL, 0, &br));
}

void test_execute_with_retry_null_stmt(void)
{
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_execute_with_retry(NULL, 1));
}

static uint64_t tv_now_ms(void)
{
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timeval tv;
    if (gettimeofday(&tv, NULL) != 0)
        return 0;
    return (uint64_t)tv.tv_sec * 1000ull + (uint64_t)tv.tv_usec / 1000ull;
#endif
}

void test_execute_with_retry_retries_on_retryable_error(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));

    sqli_stmt_t stmt;
    memset(&stmt, 0, sizeof(stmt));
    stmt.conn = &conn;
    stmt.socket_fd = -1; /* force failed send path */
    stmt.read_only = 1;  /* retry gate for safety */

    uint64_t t0 = tv_now_ms();
    sqli_status rc = sqli_execute_with_retry(&stmt, 1);
    uint64_t t1 = tv_now_ms();

    TEST_ASSERT_EQUAL_INT(SQLI_IO_ERROR, rc);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(200, t1 - t0);
}

void test_execute_with_retry_nonreadonly_does_not_retry(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));

    sqli_stmt_t stmt;
    memset(&stmt, 0, sizeof(stmt));
    stmt.conn = &conn;
    stmt.socket_fd = -1;
    stmt.read_only = 0;

    uint64_t t0 = tv_now_ms();
    sqli_status rc = sqli_execute_with_retry(&stmt, 3);
    uint64_t t1 = tv_now_ms();

    TEST_ASSERT_EQUAL_INT(SQLI_IO_ERROR, rc);
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(150, t1 - t0);
}

void test_stmt_close_null(void)
{
    sqli_stmt_close(NULL); /* should not crash */
}

void test_stmt_destroy_null(void)
{
    sqli_stmt_destroy(NULL); /* should not crash */
}

void test_stmt_next_null_result(void)
{
    sqli_stmt_t stmt;
    memset(&stmt, 0, sizeof(stmt));
    stmt.result_valid = 0;
    TEST_ASSERT_EQUAL_INT(0, sqli_stmt_next(&stmt));
}

void test_stmt_result_null(void)
{
    sqli_stmt_t stmt;
    memset(&stmt, 0, sizeof(stmt));
    stmt.result_valid = 0;
    TEST_ASSERT_NULL(sqli_stmt_result(&stmt));
}

void test_result_get_int_null(void)
{
    int32_t value = 42;
    bool is_null = true;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT, sqli_result_get_int(NULL, 0, &value, &is_null));
    TEST_ASSERT_TRUE(value == 42);
    TEST_ASSERT_TRUE(is_null);
}

void test_result_get_int64_null(void)
{
    int64_t value = 42;
    bool is_null = true;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT, sqli_result_get_int64(NULL, 0, &value, &is_null));
    TEST_ASSERT_TRUE(value == 42);
    TEST_ASSERT_TRUE(is_null);
}

void test_result_get_double_null(void)
{
    double value = 42;
    bool is_null = true;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT, sqli_result_get_double(NULL, 0, &value, &is_null));
    TEST_ASSERT_TRUE(value == 42);
    TEST_ASSERT_TRUE(is_null);
}

void test_result_get_string_null(void)
{
    const char *s = sqli_result_get_string(NULL, 0);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_STRING("", s);
}

void test_result_get_bytes_null(void)
{
    uint8_t buf[4];
    size_t len = 4;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT,
                          sqli_result_get_bytes(NULL, 0, buf, len, &len, &(bool){false}));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT,
                          sqli_result_get_bytes(NULL, 0, NULL, len, &len, &(bool){false}));
}

/* ----------------------------------------------------------------
 * Helpers for building mock results for full extraction tests
 * ---------------------------------------------------------------- */

static void setup_mock_result_heap(sqli_result_t **result, int ncols,
                                   const uint8_t *types, const uint32_t *offsets)
{
    *result = malloc(sizeof(sqli_result_t));
    memset(*result, 0, sizeof(sqli_result_t));

    (*result)->column_count = ncols;
    (*result)->columns = calloc((size_t)ncols, sizeof(sqli_column_info));

    const char *names[] = {"col0", "col1", "col2", "col3", "col4"};
    for (int i = 0; i < ncols; i++) {
        (*result)->columns[(size_t)i].type = (sqli_column_type)types[i];
        (*result)->columns[(size_t)i].col_start_pos = offsets[i];
        snprintf((*result)->columns[(size_t)i].name,
                 sizeof((*result)->columns[0].name), "%s",
                 names[i < 4 ? i : 3]);
    }
}

void test_result_get_int_from_mock_result(void)
{
    sqli_result_t *result;
    uint8_t types[] = {SQLI_TYPE_INT, SQLI_TYPE_SMALLINT};
    uint32_t offsets[] = {0, 4};
    setup_mock_result_heap(&result, 2, types, offsets);

    /* Build tuple: INT=100, SMALLINT=200 */
    uint8_t *tuple = malloc(6);
    tuple[0] = 0; tuple[1] = 0; tuple[2] = 0; tuple[3] = 100;
    tuple[4] = 0; tuple[5] = 200;

    result->rows = malloc(sizeof(uint8_t *));
    result->rows[0] = tuple;
    result->row_lens = malloc(sizeof(size_t));
    result->row_lens[0] = 6;
    result->row_count = 1;
    result->row_capacity = 1;
    result->cursor = 0;
    result->tuple_buffer = tuple;
    result->tuple_len = 6;
    result->current_row = 0;

    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_prepare_row_cache(result));
    TEST_ASSERT_EQUAL_INT32(100, test_read_int(result, 0));
    TEST_ASSERT_EQUAL_INT32(200, test_read_int(result, 1));

    sqli_result_destroy(result);
}

void test_result_get_string_from_mock_result(void)
{
    sqli_result_t *result;
    uint8_t types[] = {SQLI_TYPE_VARCHAR};
    uint32_t offsets[] = {0};
    setup_mock_result_heap(&result, 1, types, offsets);

    /* Build tuple: VARCHAR with "Hello" (1-byte len=5) */
    uint8_t *tuple = malloc(6);
    tuple[0] = 5; /* len */
    tuple[1] = 'H'; tuple[2] = 'e'; tuple[3] = 'l';
    tuple[4] = 'l'; tuple[5] = 'o';

    result->rows = malloc(sizeof(uint8_t *));
    result->rows[0] = tuple;
    result->row_lens = malloc(sizeof(size_t));
    result->row_lens[0] = 6;
    result->row_count = 1;
    result->row_capacity = 1;
    result->cursor = 0;
    result->tuple_buffer = tuple;
    result->tuple_len = 6;
    result->current_row = 0;

    const char *s = sqli_result_get_string(result, 0);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_STRING("Hello", s);

    sqli_result_destroy(result);
}

void test_result_next_recomputes_packed_offsets(void)
{
    sqli_result_t *result;
    uint8_t types[] = {SQLI_TYPE_CHAR, SQLI_TYPE_INT};
    uint32_t offsets[] = {13, 33292550}; /* mimic unusable DESCRIBE startPos values */
    setup_mock_result_heap(&result, 2, types, offsets);

    result->columns[0].encoded_length = 128; /* char-like field with 1-byte length prefix */
    result->columns[1].encoded_length = 4;   /* int */

    /* Tuple layout: [len=9]["systables"][int=1] */
    uint8_t *tuple = malloc(14);
    TEST_ASSERT_NOT_NULL(tuple);
    tuple[0] = 9;
    memcpy(tuple + 1, "systables", 9);
    tuple[10] = 0; tuple[11] = 0; tuple[12] = 0; tuple[13] = 1;

    result->rows = malloc(sizeof(uint8_t *));
    result->row_lens = malloc(sizeof(size_t));
    TEST_ASSERT_NOT_NULL(result->rows);
    TEST_ASSERT_NOT_NULL(result->row_lens);
    result->rows[0] = tuple;
    result->row_lens[0] = 14;
    result->row_count = 1;
    result->row_capacity = 1;
    result->cursor = -1;
    result->current_row = -1;
    result->tuple_buffer = NULL;
    result->tuple_len = 0;

    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(0, (int)result->columns[0].col_start_pos);
    TEST_ASSERT_EQUAL_INT(10, (int)result->columns[1].col_start_pos);
    TEST_ASSERT_EQUAL_STRING("systables", sqli_result_get_string(result, 0));
    TEST_ASSERT_EQUAL_INT(1, test_read_int(result, 1));

    sqli_result_destroy(result);
}

/* ----------------------------------------------------------------
 * MVP datatype coverage tests (DT-001..DT-504)
 * ---------------------------------------------------------------- */

static sqli_result_t *make_single_row_result(uint8_t type, uint32_t encoded_len,
                                             const uint8_t *tuple, size_t tuple_len)
{
    sqli_result_t *result = NULL;
    uint8_t types[] = {type};
    uint32_t offsets[] = {0};
    setup_mock_result_heap(&result, 1, types, offsets);
    TEST_ASSERT_NOT_NULL(result);

    result->columns[0].encoded_length = encoded_len;

    result->rows = malloc(sizeof(uint8_t *));
    result->row_lens = malloc(sizeof(size_t));
    TEST_ASSERT_NOT_NULL(result->rows);
    TEST_ASSERT_NOT_NULL(result->row_lens);

    result->rows[0] = malloc(tuple_len);
    TEST_ASSERT_NOT_NULL(result->rows[0]);
    memcpy(result->rows[0], tuple, tuple_len);
    result->row_lens[0] = tuple_len;
    result->row_count = 1;
    result->row_capacity = 1;
    result->cursor = -1;
    result->current_row = -1;
    result->tuple_buffer = NULL;
    result->tuple_len = 0;
    return result;
}

static sqli_result_t *make_two_column_result(uint8_t type0, uint32_t encoded_len0,
                                             uint8_t type1, uint32_t encoded_len1,
                                             const uint8_t *tuple, size_t tuple_len)
{
    sqli_result_t *result = NULL;
    uint8_t types[] = {type0, type1};
    uint32_t offsets[] = {0, 0};
    setup_mock_result_heap(&result, 2, types, offsets);
    TEST_ASSERT_NOT_NULL(result);

    result->columns[0].encoded_length = encoded_len0;
    result->columns[1].encoded_length = encoded_len1;

    result->rows = malloc(sizeof(uint8_t *));
    result->row_lens = malloc(sizeof(size_t));
    TEST_ASSERT_NOT_NULL(result->rows);
    TEST_ASSERT_NOT_NULL(result->row_lens);

    result->rows[0] = malloc(tuple_len);
    TEST_ASSERT_NOT_NULL(result->rows[0]);
    memcpy(result->rows[0], tuple, tuple_len);
    result->row_lens[0] = tuple_len;
    result->row_count = 1;
    result->row_capacity = 1;
    result->cursor = -1;
    result->current_row = -1;
    result->tuple_buffer = NULL;
    result->tuple_len = 0;
    return result;
}

static sqli_result_t *make_three_column_result(uint8_t type0, uint32_t encoded_len0,
                                               uint8_t type1, uint32_t encoded_len1,
                                               uint8_t type2, uint32_t encoded_len2,
                                               const uint8_t *tuple, size_t tuple_len)
{
    sqli_result_t *result = NULL;
    uint8_t types[] = {type0, type1, type2};
    uint32_t offsets[] = {0, 0, 0};
    setup_mock_result_heap(&result, 3, types, offsets);
    TEST_ASSERT_NOT_NULL(result);

    result->columns[0].encoded_length = encoded_len0;
    result->columns[1].encoded_length = encoded_len1;
    result->columns[2].encoded_length = encoded_len2;

    result->rows = malloc(sizeof(uint8_t *));
    result->row_lens = malloc(sizeof(size_t));
    TEST_ASSERT_NOT_NULL(result->rows);
    TEST_ASSERT_NOT_NULL(result->row_lens);

    result->rows[0] = malloc(tuple_len);
    TEST_ASSERT_NOT_NULL(result->rows[0]);
    memcpy(result->rows[0], tuple, tuple_len);
    result->row_lens[0] = tuple_len;
    result->row_count = 1;
    result->row_capacity = 1;
    result->cursor = -1;
    result->current_row = -1;
    result->tuple_buffer = NULL;
    result->tuple_len = 0;
    return result;
}

void test_dt_001_varchar_roundtrip_ascii(void)
{
    /* [len=5]hello */
    const uint8_t tuple[] = {5, 'h', 'e', 'l', 'l', 'o'};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_VARCHAR, 0, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_STRING("hello", sqli_result_get_string(result, 0));
    sqli_result_destroy(result);
}

void test_dt_002_varchar_roundtrip_utf8(void)
{
    /* [len=7]Gr\xc3\xbc\xc3\x9fe */
    const uint8_t tuple[] = {7, 'G', 'r', 0xC3, 0xBC, 0xC3, 0x9F, 'e'};
    const char *expected = "Gr\xC3\xBC\xC3\x9F" "e";
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_VARCHAR, 0, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_STRING(expected, sqli_result_get_string(result, 0));
    sqli_result_destroy(result);
}

void test_dt_003_char_padding_trim(void)
{
    /* CHAR fixed-width 4, payload \"AB  \" */
    const uint8_t tuple[] = {'A', 'B', ' ', ' '};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_CHAR, 4, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_STRING("AB", sqli_result_get_string(result, 0));
    sqli_result_destroy(result);
}

void test_dt_004_char_padding_preserve_when_trim_disabled(void)
{
    const uint8_t tuple[] = {'A', 'B', ' ', ' '};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_CHAR, 4, tuple, sizeof(tuple));
    sqli_conn_t *conn = NULL;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_create(&conn));
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_set_trim_trailing_spaces(conn, 0));
    result->owner_conn = conn;

    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_STRING("AB  ", sqli_result_get_string(result, 0));

    sqli_result_destroy(result);
    sqli_destroy(conn);
}

void test_dt_005_empty_string_vs_no_row(void)
{
    const uint8_t tuple[] = {0};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_VARCHAR, 0, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_STRING("", sqli_result_get_string(result, 0));
    TEST_ASSERT_EQUAL_STRING("", sqli_result_get_string(result, 99)); /* out-of-range behaves as empty */
    sqli_result_destroy(result);
}

void test_dt_009_lvarchar_roundtrip(void)
{
    /* [len16=5]hello */
    const uint8_t tuple[] = {0x00, 0x05, 'h', 'e', 'l', 'l', 'o'};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_LVARCHAR, 128, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_STRING("hello", sqli_result_get_string(result, 0));
    sqli_result_destroy(result);
}

void test_dt_010_lvarchar_marker_len8_roundtrip(void)
{
    /* [marker=0][len8=5]hello */
    const uint8_t tuple[] = {0x00, 0x00, 0x00, 0x00, 0x05, 'h', 'e', 'l', 'l', 'o'};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_LVARCHAR, 128, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_STRING("hello", sqli_result_get_string(result, 0));
    sqli_result_destroy(result);
}

void test_dt_011_lvarchar_long_value_roundtrip(void)
{
    /* LVARCHAR header is always [3-byte zero prefix][2-byte BE length]
     * [payload] — there is no separate "1-byte length" vs. "2-byte
     * length" format switch. What earlier looked like a distinct
     * 1-byte-length encoding for short values was a misreading: the
     * apparent 1-byte length was really the low byte of the 2-byte
     * length field, with a zero high byte that only stays zero for
     * values under 256 bytes. This test uses a 300-byte payload (over
     * the old, wrong 255-byte assumption) to force the length's high
     * byte nonzero and catch any regression back to a 1-byte-length
     * reading, which would silently truncate the string.
     * Verified via wire capture against a live server: two independent
     * long text values (698 and 760 bytes) decoded via this exact
     * [3-byte prefix][2-byte length] layout. */
    char payload[300];
    memset(payload, 'x', sizeof(payload));
    uint8_t tuple[5 + sizeof(payload)];
    tuple[0] = 0x00; tuple[1] = 0x00; tuple[2] = 0x00;
    tuple[3] = (uint8_t)(sizeof(payload) >> 8);
    tuple[4] = (uint8_t)(sizeof(payload) & 0xFF);
    memcpy(tuple + 5, payload, sizeof(payload));

    sqli_result_t *result = make_single_row_result(SQLI_TYPE_LVARCHAR, 8000, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    char out[512];
    size_t out_len = sizeof(out);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_string_len(result, 0, out, out_len, &out_len, &(bool){false}));
    TEST_ASSERT_EQUAL_INT(sizeof(payload) + 1, out_len);
    TEST_ASSERT_EQUAL_INT(0, memcmp(out, payload, sizeof(payload)));
    sqli_result_destroy(result);
}

void test_dt_012_lvarchar_null_roundtrip(void)
{
    /* NULL LVARCHAR is signaled by a nonzero 4-byte marker followed by
     * a zero 1-byte length (5-byte header, no payload) — distinct from
     * the 6-byte marker/2-byte-length header used for non-NULL values.
     * A naive check-6-byte-header-first parser can misread the NULL
     * encoding's trailing zero length byte plus the next column's first
     * byte as a valid (empty) 6-byte-header value, silently consuming
     * one extra byte and desynchronizing every following column.
     * Verified via wire capture against a live server: a NULL LVARCHAR
     * column followed by a nonzero BIGINT column. */
    const uint8_t tuple[] = {
        0x01, 0x00, 0x00, 0x00, 0x00,             /* c_lvarchar: NULL (5-byte header) */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x6f /* c_bigint: 111 */
    };
    sqli_result_t *result = make_two_column_result(
        SQLI_TYPE_LVARCHAR, 200, SQLI_TYPE_BIGINT, 8, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_is_null(result, 0));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_is_null(result, 1));
    TEST_ASSERT_EQUAL_INT64(111, test_read_int64(result, 1));
    sqli_result_destroy(result);
}

void test_dt_013_lvarchar_empty_string_short_column_roundtrip(void)
{
    /* An empty (non-NULL) LVARCHAR string uses the 5-byte header:
     * [3-byte zero prefix][2-byte length=0], no payload. Verified via
     * wire capture against a live server: an empty LVARCHAR column
     * immediately followed by a fixed-width CHAR column of spaces,
     * then further SMALLINT columns. */
    const uint8_t tuple[] = {
        0x00, 0x00, 0x00, 0x00, 0x00,       /* c_lvarchar: "" (5-byte header) */
        0x20, 0x20, 0x20,                   /* c_char: "   " (3-byte fixed CHAR) */
        0x00, 0x01                          /* c_smallint: 1 */
    };
    sqli_result_t *result = make_three_column_result(
        SQLI_TYPE_LVARCHAR, 80, SQLI_TYPE_CHAR, 3, SQLI_TYPE_SMALLINT, 2,
        tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_is_null(result, 0));
    TEST_ASSERT_EQUAL_STRING("", sqli_result_get_string(result, 0));
    TEST_ASSERT_EQUAL_INT(1, test_read_int(result, 2));
    sqli_result_destroy(result);
}

void test_dt_101_smallint_bounds(void)
{
    const uint8_t tuple_min[] = {0x80, 0x01}; /* -32767 */
    sqli_result_t *min_result = make_single_row_result(SQLI_TYPE_SMALLINT, 2, tuple_min, sizeof(tuple_min));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(min_result));
    TEST_ASSERT_EQUAL_INT(-32767, test_read_int(min_result, 0));
    sqli_result_destroy(min_result);

    const uint8_t tuple_max[] = {0x7F, 0xFF}; /* 32767 */
    sqli_result_t *max_result = make_single_row_result(SQLI_TYPE_SMALLINT, 2, tuple_max, sizeof(tuple_max));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(max_result));
    TEST_ASSERT_EQUAL_INT(32767, test_read_int(max_result, 0));
    sqli_result_destroy(max_result);
}

void test_dt_101_smallint_null(void)
{
    const uint8_t tuple[] = {0x80, 0x00}; /* SMALLINT NULL sentinel */
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_SMALLINT, 2, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_is_null(result, 0));
    TEST_ASSERT_EQUAL_INT(0, test_read_int(result, 0));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_was_null(result));
    sqli_result_destroy(result);
}

void test_dt_102_integer_bounds(void)
{
    const uint8_t tuple_min[] = {0x80, 0x00, 0x00, 0x01}; /* -2147483647 */
    sqli_result_t *min_result = make_single_row_result(SQLI_TYPE_INT, 4, tuple_min, sizeof(tuple_min));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(min_result));
    TEST_ASSERT_EQUAL_INT32(-2147483647, test_read_int(min_result, 0));
    sqli_result_destroy(min_result);

    const uint8_t tuple_max[] = {0x7F, 0xFF, 0xFF, 0xFF}; /* INT32_MAX */
    sqli_result_t *max_result = make_single_row_result(SQLI_TYPE_INT, 4, tuple_max, sizeof(tuple_max));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(max_result));
    TEST_ASSERT_EQUAL_INT32(INT32_MAX, test_read_int(max_result, 0));
    sqli_result_destroy(max_result);
}

void test_dt_102_integer_null(void)
{
    const uint8_t tuple[] = {0x80, 0x00, 0x00, 0x00}; /* INT NULL sentinel */
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_INT, 4, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_is_null(result, 0));
    TEST_ASSERT_EQUAL_INT(0, test_read_int(result, 0));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_was_null(result));
    sqli_result_destroy(result);
}

void test_dt_103_bigint_bounds(void)
{
    const uint8_t tuple_min[] = {0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01}; /* -9223372036854775807LL */
    sqli_result_t *min_result = make_single_row_result(SQLI_TYPE_BIGINT, 8, tuple_min, sizeof(tuple_min));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(min_result));
    TEST_ASSERT_EQUAL_INT64(-9223372036854775807LL, test_read_int64(min_result, 0));
    sqli_result_destroy(min_result);

    const uint8_t tuple_max[] = {0x7F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}; /* INT64_MAX */
    sqli_result_t *max_result = make_single_row_result(SQLI_TYPE_BIGINT, 8, tuple_max, sizeof(tuple_max));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(max_result));
    TEST_ASSERT_EQUAL_INT64(INT64_MAX, test_read_int64(max_result, 0));
    sqli_result_destroy(max_result);
}

void test_dt_103_bigint_null(void)
{
    const uint8_t tuple[] = {0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}; /* BIGINT NULL sentinel */
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_BIGINT, 8, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_is_null(result, 0));
    TEST_ASSERT_EQUAL_INT(0, test_read_int64(result, 0));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_was_null(result));
    sqli_result_destroy(result);
}

void test_dt_104_serial8_bounds(void)
{
    /* sign + low32 + high32 */
    const uint8_t tuple_min[] = {0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00};
    sqli_result_t *min_result = make_single_row_result(SQLI_TYPE_SERIAL8, 10,
                                                        tuple_min, sizeof(tuple_min));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(min_result));
    TEST_ASSERT_EQUAL_INT64(INT64_MIN, test_read_int64(min_result, 0));
    sqli_result_destroy(min_result);

    const uint8_t tuple_max[] = {0x00, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F, 0xFF, 0xFF, 0xFF};
    sqli_result_t *max_result = make_single_row_result(SQLI_TYPE_SERIAL8, 10,
                                                        tuple_max, sizeof(tuple_max));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(max_result));
    TEST_ASSERT_EQUAL_INT64(INT64_MAX, test_read_int64(max_result, 0));
    sqli_result_destroy(max_result);
}

void test_dt_201_decimal_roundtrip_precision_scale(void)
{
    uint8_t digits[9] = {1,2,3,4,5,6,7,8,9};
    uint8_t buf[32];
    size_t n = sqli_encode_decimal(buf, sizeof(buf), 9, 4, 0, digits);
    TEST_ASSERT_GREATER_THAN(0, n);

    uint8_t scale = 0;
    int negative = 0;
    uint8_t out_digits[15] = {0};
    int decoded = sqli_decode_decimal(buf, n, 9, &scale, &negative, out_digits);
    TEST_ASSERT_EQUAL_INT(9, decoded);
    TEST_ASSERT_EQUAL_UINT8(4, scale);
    TEST_ASSERT_EQUAL_INT(0, negative);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(digits, out_digits, 9);
}

void test_dt_201_decimal_get_double_packed(void)
{
    /* Observed live wire for DECIMAL(12,4) value 12345.6789 */
    const uint8_t tuple[] = {0xC3, 0x01, 0x17, 0x2D, 0x43, 0x59, 0x00};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_DECIMAL, 0x00000C04u,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_FLOAT_WITHIN(0.000001f, 12345.6789f,
                             (float)test_read_double(result, 0));
    sqli_result_destroy(result);
}

void test_dt_202_numeric_get_double_packed(void)
{
    /* Observed live wire for NUMERIC(10,3) value -42.125 */
    const uint8_t tuple[] = {0x3E, 0x39, 0x57, 0x32, 0x00, 0x00, 0x00};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_DECIMAL, 0x00000A03u,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_FLOAT_WITHIN(0.000001f, -42.125f,
                             (float)test_read_double(result, 0));
    sqli_result_destroy(result);
}

void test_dt_203_money_get_double_packed(void)
{
    /* Observed live wire for MONEY(12,2) value -98765.43 */
    const uint8_t tuple[] = {0x3C, 0x5A, 0x0C, 0x22, 0x39, 0x00, 0x00};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_MONEY, 0x00000C02u,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_FLOAT_WITHIN(0.000001f, -98765.43f,
                             (float)test_read_double(result, 0));
    sqli_result_destroy(result);
}

void test_dt_301_float_double_roundtrip(void)
{
    /* big-endian IEEE754 for 3.5 */
    const uint8_t tuple[] = {0x40, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_FLOAT, 8, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_FLOAT_WITHIN(0.000001f, 3.5f, (float)test_read_double(result, 0));
    sqli_result_destroy(result);
}

void test_dt_401_date_roundtrip(void)
{
    int32_t days = 45205; /* arbitrary positive day count */
    TEST_ASSERT_EQUAL_INT32(days, sqli_decode_date(sqli_encode_date(days)));
}

void test_dt_402_date_string_epoch_mapping(void)
{
    const uint8_t tuple_epoch[] = {0x00, 0x00, 0x00, 0x00}; /* day 0 */
    sqli_result_t *r0 = make_single_row_result(SQLI_TYPE_DATE, 4, tuple_epoch, sizeof(tuple_epoch));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(r0));
    TEST_ASSERT_EQUAL_STRING("1899-12-31", sqli_result_get_date_string(r0, 0));
    sqli_result_destroy(r0);

    const uint8_t tuple_unix[] = {0x00, 0x00, 0x63, 0xE0}; /* 25568 */
    sqli_result_t *r1 = make_single_row_result(SQLI_TYPE_DATE, 4, tuple_unix, sizeof(tuple_unix));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(r1));
    TEST_ASSERT_EQUAL_STRING("1970-01-01", sqli_result_get_date_string(r1, 0));
    sqli_result_destroy(r1);
}

void test_dt_501_boolean_roundtrip(void)
{
    /* Informix BOOLEAN arrives as [00000000][len][ascii 't'/'f'] for
     * non-NULL values (verified via wire capture against a live
     * server, table sqli_typetest). */
    const uint8_t tuple_true_ascii[] = {0, 0, 0, 0, 1, 't'};
    sqli_result_t *true_ascii = make_single_row_result(SQLI_TYPE_BOOL, 1,
                                                       tuple_true_ascii,
                                                       sizeof(tuple_true_ascii));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(true_ascii));
    TEST_ASSERT_EQUAL_INT(1, test_read_int(true_ascii, 0));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_was_null(true_ascii));
    sqli_result_destroy(true_ascii);

    const uint8_t tuple_false_ascii[] = {0, 0, 0, 0, 1, 'f'};
    sqli_result_t *false_ascii = make_single_row_result(SQLI_TYPE_BOOL, 1,
                                                        tuple_false_ascii,
                                                        sizeof(tuple_false_ascii));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(false_ascii));
    TEST_ASSERT_EQUAL_INT(0, test_read_int(false_ascii, 0));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_was_null(false_ascii));
    sqli_result_destroy(false_ascii);
}

void test_dt_502_boolean_null_roundtrip(void)
{
    /* NULL BOOLEAN uses the same nonzero-marker/zero-length encoding as
     * NULL LVARCHAR: a 5-byte [4-byte nonzero marker][1-byte len=0], no
     * payload — not a bare 1-byte sentinel. Verified via wire capture
     * against a live server (table sqli_typetest): a NULL c_bool
     * column followed by a non-NULL c_lvarchar column showed the
     * marker/len pattern spans exactly 5
     * bytes before the next column's data begins. */
    const uint8_t tuple_null[] = {0x01, 0x00, 0x00, 0x00, 0x00};
    sqli_result_t *null_result = make_single_row_result(SQLI_TYPE_BOOL, 1,
                                                        tuple_null,
                                                        sizeof(tuple_null));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(null_result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_is_null(null_result, 0));
    TEST_ASSERT_EQUAL_INT(0, test_read_int(null_result, 0));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_was_null(null_result));
    sqli_result_destroy(null_result);
}

void test_dt_503_boolean_true_0xff_roundtrip(void)
{
    /* Spec §5.5: alternative boolean true payload 0xFF */
    const uint8_t tuple_true_ff[] = {0, 0, 0, 0, 1, 0xFF};
    sqli_result_t *true_ff = make_single_row_result(SQLI_TYPE_BOOL, 1,
                                                    tuple_true_ff,
                                                    sizeof(tuple_true_ff));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(true_ff));
    TEST_ASSERT_EQUAL_INT(1, test_read_int(true_ff, 0));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_was_null(true_ff));
    sqli_result_destroy(true_ff);
}

void test_dt_204_decimal_get_string_and_null(void)
{
    const uint8_t tuple[] = {0xC3, 0x01, 0x17, 0x2D, 0x43, 0x59, 0x00};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_DECIMAL, 0x00000C04u,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_STRING("12345.6789", sqli_result_get_decimal_string(result, 0));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_was_null(result));
    sqli_result_destroy(result);
}

void test_dt_205_decimal_get_string_floating_scale(void)
{
    /* encoded_length's low byte 0xFF marks an Informix "floating
     * decimal" column (DECIMAL(p) declared with no fixed scale). The
     * packed value below decodes to 2000.00 (base-100 digits 20 00 00,
     * exponent implying 2 fractional digits), but those fractional
     * digits are zero and should be stripped from the rendered string
     * — there is no declared scale telling us to keep them. Verified
     * against a live server: a floating-decimal column holding whole
     * numbers like 10 or 15000 rendered as "10.000000" / "15000.000000"
     * before this fix (a hardcoded 6-digit fallback scale), instead of
     * the correct "10" / "15000". */
    const uint8_t tuple[] = {0xC6, 0x00, 0x00, 0x00, 0x00, 0x14, 0x00};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_DECIMAL, 0x00000BFFu,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_STRING("2000", sqli_result_get_decimal_string(result, 0));
    sqli_result_destroy(result);
}

void test_dt_206_result_is_null_and_was_null(void)
{
    const uint8_t tuple[] = {0, 0, 0, 0};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_INT, 4, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_is_null(result, 0));
    (void)test_read_int(result, 0);
    TEST_ASSERT_EQUAL_INT(0, sqli_result_was_null(result));
    sqli_result_destroy(result);
}

void test_dt_207_float_smfloat_null_detection(void)
{
    /* SMALLFLOAT NULL sentinel: all 4 bytes 0xFF (spec §5.2) */
    const uint8_t smfloat_null[] = {0xFF, 0xFF, 0xFF, 0xFF};
    sqli_result_t *res1 = make_single_row_result(SQLI_TYPE_SMFLOAT, 4, smfloat_null, sizeof(smfloat_null));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(res1));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_is_null(res1, 0));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, (float)test_read_double(res1, 0));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_was_null(res1));
    sqli_result_destroy(res1);

    /* FLOAT NULL sentinel: all 8 bytes 0xFF (spec §5.2) */
    const uint8_t float_null[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    sqli_result_t *res2 = make_single_row_result(SQLI_TYPE_FLOAT, 8, float_null, sizeof(float_null));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(res2));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_is_null(res2, 0));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, (float)test_read_double(res2, 0));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_was_null(res2));
    sqli_result_destroy(res2);

    /* Non-null float: 1.0 in IEEE 754 double big endian: 0x3FF0000000000000 */
    const uint8_t float_val[] = {0x3F, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    sqli_result_t *res3 = make_single_row_result(SQLI_TYPE_FLOAT, 8, float_val, sizeof(float_val));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(res3));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_is_null(res3, 0));
    TEST_ASSERT_FLOAT_WITHIN(0.0001f, 1.0f, (float)test_read_double(res3, 0));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_was_null(res3));
    sqli_result_destroy(res3);
}

void test_dt_208_smfloat_decoding(void)
{
    /* 3.14f in IEEE-754 single precision float: 0x4048F5C3 */
    const uint8_t smfloat_val[] = {0x40, 0x48, 0xF5, 0xC3};
    sqli_result_t *res = make_single_row_result(SQLI_TYPE_SMFLOAT, 4, smfloat_val, sizeof(smfloat_val));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(res));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_is_null(res, 0));
    TEST_ASSERT_FLOAT_WITHIN(0.0001f, 3.14f, (float)test_read_double(res, 0));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_was_null(res));
    sqli_result_destroy(res);
}

typedef struct {
    size_t seen;
} stream_ctx_t;

static int count_stream_chunk(const uint8_t *chunk, size_t len, void *ctx)
{
    (void)chunk;
    stream_ctx_t *s = (stream_ctx_t *)ctx;
    s->seen += len;
    return 0;
}

void test_dt_611_stream_bytes_chunked(void)
{
    const uint8_t tuple[] = {5, 'h', 'e', 'l', 'l', 'o'};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_VARCHAR, 0, tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));

    stream_ctx_t s = {0};
    TEST_ASSERT_EQUAL_INT(SQLI_OK,
                          sqli_result_stream_bytes(result, 0, 2, count_stream_chunk, &s));
    TEST_ASSERT_EQUAL_UINT(5, (unsigned)s.seen);
    sqli_result_destroy(result);
}

void test_dt_412_datetime_semantic_object(void)
{
    /* DATETIME YEAR TO SECOND: 2026-06-20 12:34:56 */
    const uint8_t tuple[] = {0xC7, 20, 26, 6, 20, 12, 34, 56};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_DATETIME, 0x00000E0Au,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));

    sqli_datetime_parts_t dt;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, test_datetime_parts(result, 0, &dt));
    TEST_ASSERT_EQUAL_INT(0, dt.is_null);
    TEST_ASSERT_EQUAL_INT(2026, dt.year);
    TEST_ASSERT_EQUAL_INT(6, dt.month);
    TEST_ASSERT_EQUAL_INT(20, dt.day);
    TEST_ASSERT_EQUAL_INT(12, dt.hour);
    TEST_ASSERT_EQUAL_INT(34, dt.minute);
    TEST_ASSERT_EQUAL_INT(56, dt.second);
    TEST_ASSERT_EQUAL_INT(0, dt.range.fractional_digits);
    sqli_result_destroy(result);
}

void test_dt_413_interval_semantic_object(void)
{
    /* INTERVAL DAY TO SECOND: 12 03:04:05 */
    const uint8_t tuple[] = {0xC4, 12, 3, 4, 5};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_INTERVAL, 0x0000084Au,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));

    sqli_interval_parts_t iv;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, test_interval_parts(result, 0, &iv));
    TEST_ASSERT_EQUAL_INT(0, iv.is_null);
    TEST_ASSERT_EQUAL_INT(0, iv.negative);
    TEST_ASSERT_EQUAL_INT(12, iv.days);
    TEST_ASSERT_EQUAL_INT(3, iv.hours);
    TEST_ASSERT_EQUAL_INT(4, iv.minutes);
    TEST_ASSERT_EQUAL_INT(5, iv.seconds);
    sqli_result_destroy(result);
}

void test_dt_414_datetime_interval_two_column_layout(void)
{
    /* Live row layout is fixed-width decimal payload without len16 prefixes. */
    const uint8_t tuple[] = {
        0xC7, 20, 26, 6, 20, 12, 34, 56,
        0xC4, 12, 3, 4, 5
    };

    sqli_result_t *result = NULL;
    uint8_t types[] = {SQLI_TYPE_DATETIME, SQLI_TYPE_INTERVAL};
    uint32_t offsets[] = {0, 0};
    setup_mock_result_heap(&result, 2, types, offsets);
    TEST_ASSERT_NOT_NULL(result);
    result->columns[0].encoded_length = 0x00000E0Au;
    result->columns[1].encoded_length = 0x0000084Au;

    result->rows = malloc(sizeof(uint8_t *));
    result->row_lens = malloc(sizeof(size_t));
    TEST_ASSERT_NOT_NULL(result->rows);
    TEST_ASSERT_NOT_NULL(result->row_lens);
    result->rows[0] = malloc(sizeof(tuple));
    TEST_ASSERT_NOT_NULL(result->rows[0]);
    memcpy(result->rows[0], tuple, sizeof(tuple));
    result->row_lens[0] = sizeof(tuple);
    result->row_count = 1;
    result->row_capacity = 1;
    result->cursor = -1;
    result->current_row = -1;
    result->tuple_buffer = NULL;
    result->tuple_len = 0;

    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(0, (int)result->columns[0].col_start_pos);
    TEST_ASSERT_EQUAL_INT(8, (int)result->columns[1].col_start_pos);

    sqli_datetime_parts_t dt;
    sqli_interval_parts_t iv;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, test_datetime_parts(result, 0, &dt));
    TEST_ASSERT_EQUAL_INT(SQLI_OK, test_interval_parts(result, 1, &iv));
    TEST_ASSERT_EQUAL_INT(0, dt.is_null);
    TEST_ASSERT_EQUAL_INT(0, iv.is_null);
    TEST_ASSERT_EQUAL_INT(2026, dt.year);
    TEST_ASSERT_EQUAL_INT(12, iv.days);
    TEST_ASSERT_EQUAL_INT(5, iv.seconds);
    sqli_result_destroy(result);
}

void test_dt_415_datetime_null_semantic_object(void)
{
    /* Spec §5.7.1: DATETIME NULL is wireWidth bytes all zero */
    const uint8_t tuple[] = {0, 0, 0, 0, 0, 0, 0, 0};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_DATETIME, 0x00000E0Au,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));

    sqli_datetime_parts_t dt;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, test_datetime_parts(result, 0, &dt));
    TEST_ASSERT_EQUAL_INT(1, dt.is_null);
    TEST_ASSERT_EQUAL_INT(1, sqli_result_is_null(result, 0));
    sqli_result_destroy(result);
}

void test_dt_416_interval_null_semantic_object(void)
{
    /* Spec §5.8.2: INTERVAL NULL is wireWidth bytes all zero */
    const uint8_t tuple[] = {0, 0, 0, 0, 0};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_INTERVAL, 0x0000084Au,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));

    sqli_interval_parts_t iv;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, test_interval_parts(result, 0, &iv));
    TEST_ASSERT_EQUAL_INT(1, iv.is_null);
    TEST_ASSERT_EQUAL_INT(1, sqli_result_is_null(result, 0));
    sqli_result_destroy(result);
}

void test_dt_timestamp_retrieval(void)
{
    /* 1. Test DATETIME YEAR TO SECOND: 2026-06-20 12:34:56 */
    const uint8_t tuple[] = {0xC7, 20, 26, 6, 20, 12, 34, 56};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_DATETIME, 0x00000E0Au,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));

    sqli_timestamp_t ts;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_timestamp(result, 0, &ts));
    TEST_ASSERT_EQUAL_INT(0, ts.is_null);
    TEST_ASSERT_EQUAL_INT(2026, ts.year);
    TEST_ASSERT_EQUAL_INT(6, ts.month);
    TEST_ASSERT_EQUAL_INT(20, ts.day);
    TEST_ASSERT_EQUAL_INT(12, ts.hour);
    TEST_ASSERT_EQUAL_INT(34, ts.minute);
    TEST_ASSERT_EQUAL_INT(56, ts.second);
    TEST_ASSERT_EQUAL_INT(0, ts.microsecond);
    sqli_result_destroy(result);

    /* 2. Test DATE: 2024-06-15 (represented as days since 1899-12-31, 2024-06-15 is 45457 days) */
    const uint8_t date_tuple[] = {0x00, 0x00, 0xB1, 0x91};
    result = make_single_row_result(SQLI_TYPE_DATE, 4, date_tuple, sizeof(date_tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_timestamp(result, 0, &ts));
    TEST_ASSERT_EQUAL_INT(0, ts.is_null);
    TEST_ASSERT_EQUAL_INT(2024, ts.year);
    TEST_ASSERT_EQUAL_INT(6, ts.month);
    TEST_ASSERT_EQUAL_INT(15, ts.day);
    TEST_ASSERT_EQUAL_INT(0, ts.hour);
    TEST_ASSERT_EQUAL_INT(0, ts.minute);
    TEST_ASSERT_EQUAL_INT(0, ts.second);
    TEST_ASSERT_EQUAL_INT(0, ts.microsecond);
    sqli_result_destroy(result);

    /* 3. Test string fallback */
    const char *str_val = "2026-06-28 02:29:16.123456";
    size_t str_len = strlen(str_val);
    uint8_t *str_tuple = malloc(1 + str_len);
    str_tuple[0] = (uint8_t)str_len;
    memcpy(str_tuple + 1, str_val, str_len);

    result = make_single_row_result(SQLI_TYPE_VARCHAR, 0, str_tuple, 1 + str_len);
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_timestamp(result, 0, &ts));
    TEST_ASSERT_EQUAL_INT(0, ts.is_null);
    TEST_ASSERT_EQUAL_INT(2026, ts.year);
    TEST_ASSERT_EQUAL_INT(6, ts.month);
    TEST_ASSERT_EQUAL_INT(28, ts.day);
    TEST_ASSERT_EQUAL_INT(2, ts.hour);
    TEST_ASSERT_EQUAL_INT(29, ts.minute);
    TEST_ASSERT_EQUAL_INT(16, ts.second);
    TEST_ASSERT_EQUAL_INT(123456, ts.microsecond);

    sqli_result_destroy(result);
    free(str_tuple);
}

void test_sqli_epoch_helpers(void)
{
    /* 1. Test timestamp to epoch conversions */
    sqli_timestamp_t ts = {
        .is_null = false,
        .year = 2026,
        .month = 6,
        .day = 28,
        .hour = 2,
        .minute = 33,
        .second = 15,
        .microsecond = 123456
    };

    int32_t days = sqli_timestamp_to_epoch_days(&ts);
    TEST_ASSERT_EQUAL_INT32(20632, days);

    int64_t sec = sqli_timestamp_to_epoch_sec(&ts);
    TEST_ASSERT_EQUAL_INT64(1782613995LL, sec);

    int64_t ms = sqli_timestamp_to_epoch_ms(&ts);
    TEST_ASSERT_EQUAL_INT64(1782613995123LL, ms);

    /* 2. Test epoch to timestamp conversions */
    sqli_timestamp_t ts2;
    sqli_timestamp_from_epoch_sec(&ts2, 1782613995LL);
    TEST_ASSERT_EQUAL_INT(0, ts2.is_null);
    TEST_ASSERT_EQUAL_INT(2026, ts2.year);
    TEST_ASSERT_EQUAL_INT(6, ts2.month);
    TEST_ASSERT_EQUAL_INT(28, ts2.day);
    TEST_ASSERT_EQUAL_INT(2, ts2.hour);
    TEST_ASSERT_EQUAL_INT(33, ts2.minute);
    TEST_ASSERT_EQUAL_INT(15, ts2.second);
    TEST_ASSERT_EQUAL_INT(0, ts2.microsecond);

    sqli_timestamp_from_epoch_ms(&ts2, 1782613995123LL);
    TEST_ASSERT_EQUAL_INT(0, ts2.is_null);
    TEST_ASSERT_EQUAL_INT(2026, ts2.year);
    TEST_ASSERT_EQUAL_INT(6, ts2.month);
    TEST_ASSERT_EQUAL_INT(28, ts2.day);
    TEST_ASSERT_EQUAL_INT(2, ts2.hour);
    TEST_ASSERT_EQUAL_INT(33, ts2.minute);
    TEST_ASSERT_EQUAL_INT(15, ts2.second);
    TEST_ASSERT_EQUAL_INT(123000, ts2.microsecond);

    sqli_timestamp_from_epoch_days(&ts2, 20632);
    TEST_ASSERT_EQUAL_INT(0, ts2.is_null);
    TEST_ASSERT_EQUAL_INT(2026, ts2.year);
    TEST_ASSERT_EQUAL_INT(6, ts2.month);
    TEST_ASSERT_EQUAL_INT(28, ts2.day);
    TEST_ASSERT_EQUAL_INT(0, ts2.hour);
    TEST_ASSERT_EQUAL_INT(0, ts2.minute);
    TEST_ASSERT_EQUAL_INT(0, ts2.second);
    TEST_ASSERT_EQUAL_INT(0, ts2.microsecond);

    /* 3. Test direct result epoch functions */
    const uint8_t tuple[] = {0xC7, 20, 26, 6, 28, 2, 33, 15};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_DATETIME, 0x00000E0Au,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));

    int64_t out_sec = 0;
    int64_t out_ms = 0;
    int32_t out_days = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_epoch_sec(result, 0, &out_sec));
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_epoch_ms(result, 0, &out_ms));
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_epoch_days(result, 0, &out_days));

    TEST_ASSERT_EQUAL_INT64(1782613995LL, out_sec);
    TEST_ASSERT_EQUAL_INT64(1782613995000LL, out_ms);
    TEST_ASSERT_EQUAL_INT32(20632, out_days);

    sqli_result_destroy(result);
}

/* ----------------------------------------------------------------
 * Smart-LOB creation and streaming lifecycle validation tests
 * ---------------------------------------------------------------- */

static sqli_status mock_failing_reader(void *ctx, unsigned char *buf, size_t cap, size_t *bread)
{
    (void)ctx; (void)buf; (void)cap; (void)bread;
    return SQLI_ERR;
}

static sqli_status mock_overflowing_reader(void *ctx, unsigned char *buf, size_t cap, size_t *bread)
{
    (void)ctx; (void)buf;
    *bread = cap + 1;
    return SQLI_OK;
}

void test_sblob_create_validation(void)
{
    sqli_conn_t fake_conn;
    memset(&fake_conn, 0, sizeof(fake_conn));
    fake_conn.state = SQLI_CONN_CLOSED;
    fake_conn.socket_fd = -1;

    sqli_sblob_t *lob = NULL;
    sqli_sblob_options opts = SQLI_SBLOB_OPTIONS_INIT;

    /* NULL conn or NULL out */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT, sqli_sblob_create(NULL, SQLI_SBLOB_BLOB, NULL, &lob));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT, sqli_sblob_create(&fake_conn, SQLI_SBLOB_BLOB, NULL, NULL));

    /* Invalid type */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_create(&fake_conn, (sqli_sblob_type)42, NULL, &lob));

    /* Invalid open_mode (< 0 or > 0xFFFF) */
    opts.open_mode = -1;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_create(&fake_conn, SQLI_SBLOB_BLOB, &opts, &lob));
    opts.open_mode = 0x10000;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_create(&fake_conn, SQLI_SBLOB_BLOB, &opts, &lob));
    opts.open_mode = 0;

    /* Invalid sbspace (> 127 chars) */
    char long_name[140];
    memset(long_name, 'a', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';
    opts.sbspace = long_name;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_create(&fake_conn, SQLI_SBLOB_BLOB, &opts, &lob));
    opts.sbspace = NULL;

    /* Invalid size options (< -1) */
    opts.estimated_bytes = -2;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_create(&fake_conn, SQLI_SBLOB_BLOB, &opts, &lob));
    opts.estimated_bytes = -1;

    opts.maximum_bytes = -5;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_create(&fake_conn, SQLI_SBLOB_BLOB, &opts, &lob));
    opts.maximum_bytes = -1;

    opts.extent_kib = -10;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_create(&fake_conn, SQLI_SBLOB_BLOB, &opts, &lob));
    opts.extent_kib = -1;

    /* Connection not ready */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_create(&fake_conn, SQLI_SBLOB_BLOB, NULL, &lob));
    TEST_ASSERT_NULL(lob);
    sqli_sblob_destroy(lob);
}

void test_sblob_write_buffer_validation(void)
{
    sqli_conn_t fake_conn;
    memset(&fake_conn, 0, sizeof(fake_conn));
    fake_conn.state = SQLI_CONN_READY;
    fake_conn.socket_fd = -1;

    sqli_sblob_t lob;
    memset(&lob, 0, sizeof(lob));
    lob.lofd = -1;
    lob.open = false;
    uint8_t data[10] = {0};

    /* NULL conn or NULL lob */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_write_buffer(NULL, &lob, data, sizeof(data)));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_write_buffer(&fake_conn, NULL, data, sizeof(data)));

    /* NULL buffer with length > 0 */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_write_buffer(&fake_conn, &lob, NULL, 10));

    /* Closed handle / lofd < 0 */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_write_buffer(&fake_conn, &lob, data, sizeof(data)));
    lob.open = true;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_write_buffer(&fake_conn, &lob, data, sizeof(data)));
}

void test_sblob_write_stream_validation(void)
{
    sqli_conn_t fake_conn;
    memset(&fake_conn, 0, sizeof(fake_conn));
    fake_conn.state = SQLI_CONN_READY;
    fake_conn.socket_fd = -1;

    sqli_sblob_t lob;
    memset(&lob, 0, sizeof(lob));
    lob.lofd = -1;
    lob.open = false;
    uint64_t written = 0;

    /* NULL conn, lob, or reader */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_write_stream(NULL, &lob, mock_failing_reader, NULL, &written));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_write_stream(&fake_conn, NULL, mock_failing_reader, NULL, &written));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_write_stream(&fake_conn, &lob, NULL, NULL, &written));

    /* Closed handle */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_write_stream(&fake_conn, &lob, mock_failing_reader, NULL, &written));

    /* Open handle: reader returns failure */
    lob.open = true;
    lob.lofd = 10;
    TEST_ASSERT_EQUAL_INT(SQLI_ERR, sqli_sblob_write_stream(&fake_conn, &lob, mock_failing_reader, NULL, &written));

    /* Open handle: reader exceeds buffer capacity */
    TEST_ASSERT_EQUAL_INT(SQLI_ERR, sqli_sblob_write_stream(&fake_conn, &lob, mock_overflowing_reader, NULL, &written));
}

void test_sblob_close_and_release_validation(void)
{
    sqli_conn_t fake_conn;
    memset(&fake_conn, 0, sizeof(fake_conn));
    fake_conn.state = SQLI_CONN_READY;
    fake_conn.socket_fd = -1;

    sqli_sblob_t lob;
    memset(&lob, 0, sizeof(lob));
    lob.lofd = -1;
    lob.open = false;
    lob.locator_len = 0;

    /* close_created validation */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_close_created(NULL, &lob));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_close_created(&fake_conn, NULL));
    /* Idempotent when already closed: returns SQLI_OK */
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_sblob_close_created(&fake_conn, &lob));

    /* release validation */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_release(NULL, &lob));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_release(&fake_conn, NULL));
    /* Empty locator: returns SQLI_INVALID_STATE */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_release(&fake_conn, &lob));
    lob.locator_len = SQLI_SBLOB_LOCATOR_MAX + 1;
    lob.open = true;
    lob.lofd = 123;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_release(&fake_conn, &lob));
    TEST_ASSERT_TRUE(lob.open);
    TEST_ASSERT_EQUAL_INT(123, lob.lofd);
    lob.locator_len = SIZE_MAX;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_sblob_release(&fake_conn, &lob));
}

void test_count_zero_decimal_decoding(void)
{
    /* COUNT(*) in Informix wire protocol returns DECIMAL(15,0) with value 0 */
    const uint8_t tuple[] = {0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_DECIMAL, 0x00000F00u,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_NOT_NULL(result);
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(0, test_read_int(result, 0));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_was_null(result));
    TEST_ASSERT_EQUAL_INT64(0, test_read_int64(result, 0));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_was_null(result));
    TEST_ASSERT_EQUAL_STRING("0", sqli_result_get_string(result, 0));
    sqli_result_destroy(result);
}

void test_int8_zero_get_int(void)
{
    /* INT8 representation of 0: sign = 1, low32 = 0, high32 = 0 */
    const uint8_t tuple[] = {0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_INT8, 10,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_NOT_NULL(result);
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(0, test_read_int(result, 0));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_was_null(result));
    TEST_ASSERT_EQUAL_INT64(0, test_read_int64(result, 0));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_was_null(result));
    sqli_result_destroy(result);
}

void test_interval_year_to_month_field_boundary(void)
{
    /* INTERVAL(3-2) YEAR TO MONTH: qualifier 0x0602, raw 0xC6 0x03 0x02 0x00 */
    const uint8_t tuple[] = {0xC6, 0x03, 0x02, 0x00};
    sqli_result_t *result = make_single_row_result(SQLI_TYPE_INTERVAL, 0x00000602u,
                                                    tuple, sizeof(tuple));
    TEST_ASSERT_NOT_NULL(result);
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));

    sqli_interval_parts_t iv;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, test_interval_parts(result, 0, &iv));
    TEST_ASSERT_EQUAL_INT(0, iv.is_null);
    TEST_ASSERT_EQUAL_INT(0, iv.negative);
    TEST_ASSERT_EQUAL_INT(3, iv.years);
    TEST_ASSERT_EQUAL_INT(2, iv.months);
    TEST_ASSERT_EQUAL_STRING("3-02", sqli_result_get_string(result, 0));
    sqli_result_destroy(result);
}

void test_result_get_string_len_charset_conversion_utf8(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.client_locale = "en_US.utf8";
    conn.db_locale = "en_US.819";
    conn.trim_trailing_spaces = false;

    /* Single row containing VARCHAR "Grüße " in ISO-8859-1:
     * 6 bytes payload: 'G', 'r', 0xFC, 0xDF, 'e', ' ' */
    const uint8_t tuple[] = {
        6,                                    /* 1-byte length prefix */
        'G', 'r', 0xFC, 0xDF, 'e', ' '
    };

    sqli_result_t *result = make_single_row_result(SQLI_TYPE_VARCHAR, 0, tuple, sizeof(tuple));
    TEST_ASSERT_NOT_NULL(result);
    result->owner_conn = &conn;

    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));

    /* Case 1: Ample buffer with guards */
    enum { GUARD_BYTE = 0xA5 };
    unsigned char buf1[32];
    memset(buf1, GUARD_BYTE, sizeof(buf1));
    size_t len1 = 20;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_string_len(result, 0, (char *)buf1 + 1, len1, &len1, &(bool){false}));
    TEST_ASSERT_EQUAL_UINT32(9u, (uint32_t)len1); /* "Grüße " is 8 UTF-8 bytes */
    TEST_ASSERT_EQUAL_UINT8(GUARD_BYTE, buf1[0]);
    TEST_ASSERT_EQUAL_UINT8(GUARD_BYTE, buf1[21]);
    TEST_ASSERT_EQUAL_STRING("Gr\xC3\xBC\xC3\x9F" "e ", (char *)buf1 + 1);

    /* Case 2: Tight capacity = sizeof("Grü") = 5 bytes (4 string bytes + NUL) */
    unsigned char buf2[16];
    memset(buf2, GUARD_BYTE, sizeof(buf2));
    size_t cap2 = sizeof("Gr\xC3\xBC"); /* 5 bytes: 'G', 'r', 0xC3, 0xBC, '\0' */
    size_t len2 = cap2;
    TEST_ASSERT_EQUAL_INT(SQLI_BUFFER_TOO_SMALL, sqli_result_get_string_len(result, 0, (char *)buf2 + 1, len2, &len2, &(bool){false}));
    TEST_ASSERT_EQUAL_UINT32(9u, (uint32_t)len2);
    TEST_ASSERT_EQUAL_UINT8(GUARD_BYTE, buf2[0]);
    TEST_ASSERT_EQUAL_UINT8(GUARD_BYTE, buf2[cap2 + 1]);
    TEST_ASSERT_EACH_EQUAL_UINT8(GUARD_BYTE, buf2, sizeof(buf2));

    /* Case 3: Trimming enabled */
    conn.trim_trailing_spaces = true;
    char buf3[32];
    size_t len3 = sizeof(buf3);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_string_len(result, 0, buf3, len3, &len3, &(bool){false}));
    TEST_ASSERT_EQUAL_UINT32(8u, (uint32_t)len3); /* "Grüße" without trailing space */
    TEST_ASSERT_EQUAL_STRING("Gr\xC3\xBC\xC3\x9F" "e", buf3);

    sqli_charset_decoder_close(&conn.decode_cs);
    sqli_result_destroy(result);
}

void test_result_get_string_len_typed_columns(void)
{
    /* DECIMAL(12,4) with value 12345.6789 */
    const uint8_t dec_tuple[] = {0xC3, 0x01, 0x17, 0x2D, 0x43, 0x59, 0x00};
    sqli_result_t *res_dec = make_single_row_result(SQLI_TYPE_DECIMAL, 0x00000C04u,
                                                     dec_tuple, sizeof(dec_tuple));
    TEST_ASSERT_NOT_NULL(res_dec);
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(res_dec));
    char dec_out[32];
    size_t dec_len = sizeof(dec_out);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_string_len(res_dec, 0, dec_out, dec_len, &dec_len, &(bool){false}));
    TEST_ASSERT_EQUAL_STRING("12345.6789", dec_out);
    TEST_ASSERT_EQUAL_UINT32(11u, (uint32_t)dec_len);
    sqli_result_destroy(res_dec);

    /* INTERVAL YEAR TO MONTH with value "3-02" */
    const uint8_t iv_tuple[] = {0xC6, 0x03, 0x02, 0x00};
    sqli_result_t *res_iv = make_single_row_result(SQLI_TYPE_INTERVAL, 0x00000602u,
                                                    iv_tuple, sizeof(iv_tuple));
    TEST_ASSERT_NOT_NULL(res_iv);
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(res_iv));
    char iv_out[32];
    size_t iv_len = sizeof(iv_out);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_string_len(res_iv, 0, iv_out, iv_len, &iv_len, &(bool){false}));
    TEST_ASSERT_EQUAL_STRING("3-02", iv_out);
    TEST_ASSERT_EQUAL_UINT32(5u, (uint32_t)iv_len);
    sqli_result_destroy(res_iv);
}




void test_interval_odd_precision_fraction_preserves_next_column(void)
{
    /* Live row layout is fixed-width decimal payload without len16 prefixes. */
    const uint8_t tuple[] = {
        /* DAY(3) TO FRACTION(5): 9 bytes, including the leading half-pair. */
        0xC4, 3, 3, 27, 1, 12, 34, 50, 0,
        /* YEAR(3) TO MONTH: 3 years, 2 months. */
        0xC6, 3, 2, 0
    };

    sqli_result_t *result = NULL;
    uint8_t types[] = {SQLI_TYPE_INTERVAL, SQLI_TYPE_INTERVAL};
    uint32_t offsets[] = {0, 0};
    setup_mock_result_heap(&result, 2, types, offsets);
    TEST_ASSERT_NOT_NULL(result);
    result->columns[0].encoded_length = 0x00000E4Fu;
    result->columns[1].encoded_length = 0x00000502u;

    result->rows = malloc(sizeof(uint8_t *));
    result->row_lens = malloc(sizeof(size_t));
    TEST_ASSERT_NOT_NULL(result->rows);
    TEST_ASSERT_NOT_NULL(result->row_lens);
    result->rows[0] = malloc(sizeof(tuple));
    TEST_ASSERT_NOT_NULL(result->rows[0]);
    memcpy(result->rows[0], tuple, sizeof(tuple));
    result->row_lens[0] = sizeof(tuple);
    result->row_count = 1;
    result->row_capacity = 1;
    result->cursor = -1;
    result->current_row = -1;
    result->tuple_buffer = NULL;
    result->tuple_len = 0;

    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(0, (int)result->columns[0].col_start_pos);
    TEST_ASSERT_EQUAL_INT(9, (int)result->columns[1].col_start_pos);

    sqli_interval_parts_t dt;
    sqli_interval_parts_t iv;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, test_interval_parts(result, 0, &dt));
    TEST_ASSERT_EQUAL_INT(SQLI_OK, test_interval_parts(result, 1, &iv));
    TEST_ASSERT_EQUAL_INT(0, dt.is_null);
    TEST_ASSERT_EQUAL_INT(0, iv.is_null);
    TEST_ASSERT_EQUAL_INT(3, dt.days);
    TEST_ASSERT_EQUAL_INT(12345, test_fraction(dt.nanosecond, dt.range.fractional_digits));
    TEST_ASSERT_EQUAL_INT(3, iv.years);
    TEST_ASSERT_EQUAL_INT(2, iv.months);
    sqli_result_destroy(result);
}

void test_datetime_exponent_restores_leading_fields(void)
{
    /* The normalized coefficient omits the leading 00 pair of year 0001.
     * Its exponent is C6 instead of the qualifier's reference exponent C7. */
    const uint8_t year[] = {0xC6, 1, 0};
    sqli_result_t *r = make_single_row_result(SQLI_TYPE_DATETIME, 0x0400,
                                             year, sizeof(year));
    TEST_ASSERT_TRUE(sqli_result_next(r));
    sqli_datetime_parts_t value;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, test_datetime_parts(r, 0, &value));
    TEST_ASSERT_EQUAL_INT(1, value.year);
    TEST_ASSERT_EQUAL_STRING("0001", sqli_result_get_datetime_string(r, 0));
    sqli_result_destroy(r);

    const uint8_t full[] = {0xC6, 1, 1, 1, 0, 0, 0, 0, 0, 10, 0};
    r = make_single_row_result(SQLI_TYPE_DATETIME, 0x130f, full, sizeof(full));
    TEST_ASSERT_TRUE(sqli_result_next(r));
    TEST_ASSERT_EQUAL_INT(SQLI_OK, test_datetime_parts(r, 0, &value));
    TEST_ASSERT_EQUAL_INT(1, value.year);
    TEST_ASSERT_EQUAL_INT(1, value.month);
    TEST_ASSERT_EQUAL_INT(1, value.day);
    TEST_ASSERT_EQUAL_INT(1, test_fraction(value.nanosecond, value.range.fractional_digits));
    TEST_ASSERT_EQUAL_INT(5, value.range.fractional_digits);
    TEST_ASSERT_EQUAL_STRING("0001-01-01 00:00:00.00001", sqli_result_get_datetime_string(r, 0));
    sqli_result_destroy(r);
}

void test_datetime_partial_qualifier_strings(void)
{
    static const struct {
        uint32_t qualifier;
        uint8_t wire[4];
        size_t length;
        const char *text;
    } cases[] = {
        {0x0222, {0xC5, 12}, 2, "12"},
        {0x0244, {0xC4, 31}, 2, "31"},
        {0x0468, {0xC3, 23, 59}, 3, "23:59"},
        {0x048a, {0xC2, 59, 58}, 3, "59:58"},
        {0x02aa, {0xC1, 7}, 2, "07"},
        /* Leading fractional zero pairs are also omitted in normalized BCD. */
        {0x05cf, {0xBE, 10, 0, 0}, 4, ".00001"},
        {0x05cf, {0x80, 0, 0, 0}, 4, ".00000"},
        {0x05cf, {0, 0, 0, 0}, 4, ""}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        sqli_result_t *r = make_single_row_result(SQLI_TYPE_DATETIME, cases[i].qualifier,
                                                 cases[i].wire, cases[i].length);
        TEST_ASSERT_TRUE(sqli_result_next(r));
        TEST_ASSERT_EQUAL_STRING(cases[i].text, sqli_result_get_datetime_string(r, 0));
        if (cases[i].text[0] != '\0')
            TEST_ASSERT_EQUAL_STRING(cases[i].text, sqli_result_get_string(r, 0));
        sqli_result_destroy(r);
    }
}

void test_interval_second_and_fraction_only_strings(void)
{
    static const struct {
        uint32_t qualifier;
        uint8_t wire[4];
        size_t length;
        const char *text;
    } cases[] = {
        {0x03aa, {0xC2, 9, 99}, 3, "999"},
        {0x03aa, {0x3d, 90, 1}, 3, "-999"},
        {0x05ac, {0xC2, 9, 99, 99}, 4, "999.99"},
        {0x05ac, {0x3d, 90, 0, 1}, 4, "-999.99"},
        {0x05cf, {0xBE, 10, 0, 0}, 4, ".00001"},
        {0x05cf, {0x41, 90, 0, 0}, 4, "-.00001"},
        {0x05cf, {0x80, 0, 0, 0}, 4, ".00000"},
        {0x05cf, {0, 0, 0, 0}, 4, ""}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        sqli_result_t *r = make_single_row_result(SQLI_TYPE_INTERVAL, cases[i].qualifier,
                                                 cases[i].wire, cases[i].length);
        TEST_ASSERT_TRUE(sqli_result_next(r));
        TEST_ASSERT_EQUAL_STRING(cases[i].text, sqli_result_get_interval_string(r, 0));
        if (cases[i].text[0] != '\0')
            TEST_ASSERT_EQUAL_STRING(cases[i].text, sqli_result_get_string(r, 0));
        sqli_result_destroy(r);
    }
}

void test_legacy_decimal_and_epoch_overflow_guards(void)
{
    uint8_t buf[32];
    uint8_t bad_digits[4] = {1, 10, 2, 3};
    /* Digit > 9 must be rejected instead of triggering UB in negative 10's complement */
    TEST_ASSERT_EQUAL_UINT(0, sqli_encode_decimal(buf, sizeof(buf), 4, 0, 1, bad_digits));

    /* Malformed BCD nibbles (0xA..0xF) in negative decimal must return -1 cleanly */
    uint8_t bad_wire[5] = {0x00, 0x03, 0x41, 0xAF, 0x12};
    uint8_t scale = 0;
    int neg = 0;
    uint8_t out_digits[32] = {0};
    TEST_ASSERT_EQUAL_INT(-1, sqli_decode_decimal(bad_wire, sizeof(bad_wire), 4,
                                                  &scale, &neg, out_digits));
    TEST_ASSERT_EQUAL_INT(-1, sqli_decode_decimal(bad_wire, sizeof(bad_wire), 0,
                                                  &scale, &neg, out_digits));
    TEST_ASSERT_EQUAL_INT(-1, sqli_decode_decimal(bad_wire, sizeof(bad_wire), 33,
                                                  &scale, &neg, out_digits));

    /* NULL output pointers in sqli_decode_datetime must be safe */
    sqli_decode_datetime(bad_wire, sizeof(bad_wire), NULL, NULL, NULL, NULL, NULL, NULL, NULL);

    /* Extreme timestamp/epoch values must not trigger signed overflow UB */
    sqli_timestamp_t ts = {0};
    ts.year = INT32_MAX;
    ts.month = INT32_MAX;
    ts.day = INT32_MAX;
    ts.microsecond = INT32_MAX;
    TEST_ASSERT_EQUAL_INT64(INT64_MAX, sqli_timestamp_to_epoch_ms(&ts));

    ts.year = INT32_MIN;
    ts.month = INT32_MIN;
    ts.day = INT32_MIN;
    ts.microsecond = INT32_MIN;
    TEST_ASSERT_EQUAL_INT64(INT64_MIN, sqli_timestamp_to_epoch_ms(&ts));

    sqli_timestamp_from_epoch_days(&ts, INT32_MAX);
    TEST_ASSERT_FALSE(ts.is_null);
    sqli_timestamp_from_epoch_sec(&ts, INT64_MAX);
    TEST_ASSERT_FALSE(ts.is_null);
    sqli_timestamp_from_epoch_ms(&ts, INT64_MIN);
    TEST_ASSERT_FALSE(ts.is_null);
}
