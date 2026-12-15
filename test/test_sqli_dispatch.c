/*
 * Phase 3 unit tests for protocol dispatch & SQL execution.
 *
 * Tests DESCRIBE, TUPLE, DONE, ERROR parsing via local socketpairs.
 */

#define _GNU_SOURCE
#include "scalar_assertions.h"
#include "sqli_result_internal.h"
#include "unity.h"
#include "libsqli/sqli.h"
#include "libsqli/sqli_sblob.h"
#include "sqli_internal.h"
#include "sqli_protocol_internal.h"
#include "sqli_tcp.h"

#include <sys/socket.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/time.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>

static int create_socket_pair(int *read_fd, int *write_fd)
{
    int sv[2];
    if (read_fd == NULL || write_fd == NULL)
        return -1;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0)
        return -1;
    *read_fd = sv[0];
    *write_fd = sv[1];
    return 0;
}

static void set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static uint64_t monotonic_ms(void)
{
    struct timeval tv;
    if (gettimeofday(&tv, NULL) != 0)
        return 0;
    return (uint64_t)tv.tv_sec * 1000ull + (uint64_t)tv.tv_usec / 1000ull;
}

static size_t build_describe_response(uint8_t *buf, uint16_t nfields)
{
    size_t p = 0;
    buf[p++] = 0; buf[p++] = SQLI_SQ_DESCRIBE;
    buf[p++] = 0; buf[p++] = 7;  /* stmt_type */
    buf[p++] = 0; buf[p++] = 1;  /* stmt_id */
    buf[p++] = 0; buf[p++] = 0; buf[p++] = 0; buf[p++] = 0;  /* cost */
    buf[p++] = 0; buf[p++] = (uint8_t)(nfields * 4);          /* tuple_size */
    buf[p++] = 0; buf[p++] = (uint8_t)nfields;                /* nfields */
    buf[p++] = 0; buf[p++] = 0;                               /* strtab size (short) */

    for (uint16_t i = 0; i < nfields; i++) {
        uint32_t pos = (uint32_t)(i * 4);
        buf[p++] = 0; buf[p++] = 0; buf[p++] = 0; buf[p++] = (uint8_t)i;        /* field index */
        buf[p++] = 0; buf[p++] = 0; buf[p++] = (uint8_t)(pos >> 8); buf[p++] = (uint8_t)pos;
        buf[p++] = 0; buf[p++] = (uint8_t)(SQLI_TYPE_INT | SQLI_BIT_NOTNULLABLE); /* type */
        buf[p++] = 0; buf[p++] = 4;                                                /* encoded len */
    }

    return p;
}

static size_t build_tuple_response_2int(uint8_t *buf, int col0, int col1)
{
    size_t p = 0;
    buf[p++] = 0; buf[p++] = SQLI_SQ_TUPLE;
    buf[p++] = 0; buf[p++] = 0;  /* warnings */
    buf[p++] = 0; buf[p++] = 0; buf[p++] = 0; buf[p++] = 8;  /* tuple_size */
    buf[p++] = (uint8_t)(col0 >> 24);
    buf[p++] = (uint8_t)(col0 >> 16);
    buf[p++] = (uint8_t)(col0 >> 8);
    buf[p++] = (uint8_t)col0;
    buf[p++] = (uint8_t)(col1 >> 24);
    buf[p++] = (uint8_t)(col1 >> 16);
    buf[p++] = (uint8_t)(col1 >> 8);
    buf[p++] = (uint8_t)col1;
    return p;
}

static size_t build_done_response_ex(uint8_t *buf, int64_t rows_affected, int32_t row_id, uint32_t errd1)
{
    size_t p = 0;
    buf[p++] = 0; buf[p++] = SQLI_SQ_DONE;
    buf[p++] = 0; buf[p++] = 0;  /* warnings */
    buf[p++] = (uint8_t)(rows_affected >> 24);
    buf[p++] = (uint8_t)(rows_affected >> 16);
    buf[p++] = (uint8_t)(rows_affected >> 8);
    buf[p++] = (uint8_t)rows_affected;
    buf[p++] = (uint8_t)(row_id >> 24);
    buf[p++] = (uint8_t)(row_id >> 16);
    buf[p++] = (uint8_t)(row_id >> 8);
    buf[p++] = (uint8_t)row_id;
    buf[p++] = (uint8_t)(errd1 >> 24);
    buf[p++] = (uint8_t)(errd1 >> 16);
    buf[p++] = (uint8_t)(errd1 >> 8);
    buf[p++] = (uint8_t)errd1;
    buf[p++] = 0; buf[p++] = 0; buf[p++] = 0; buf[p++] = 0;  /* errd2 */
    buf[p++] = 0; buf[p++] = 0; buf[p++] = 0; buf[p++] = 0;  /* errd3 */
    return p;
}

static size_t build_done_response(uint8_t *buf, int64_t rows_affected)
{
    return build_done_response_ex(buf, rows_affected, 0, 0);
}

static size_t build_insertdone_response(uint8_t *buf, int64_t serial8)
{
    size_t p = 0;
    uint64_t mag = (serial8 < 0) ? (uint64_t)(-serial8) : (uint64_t)serial8;
    int16_t sign = (serial8 < 0) ? -1 : (serial8 > 0 ? 1 : 0);
    uint32_t lo32 = (uint32_t)(mag & 0xFFFFFFFFu);
    uint32_t hi32 = (uint32_t)(mag >> 32);

    buf[p++] = 0; buf[p++] = SQLI_SQ_INSERTDONE;
    buf[p++] = (uint8_t)(sign >> 8); buf[p++] = (uint8_t)sign;
    buf[p++] = (uint8_t)(lo32 >> 24); buf[p++] = (uint8_t)(lo32 >> 16);
    buf[p++] = (uint8_t)(lo32 >> 8);  buf[p++] = (uint8_t)lo32;
    buf[p++] = (uint8_t)(hi32 >> 24); buf[p++] = (uint8_t)(hi32 >> 16);
    buf[p++] = (uint8_t)(hi32 >> 8);  buf[p++] = (uint8_t)hi32;
    return p;
}

static size_t build_error_response_with_message(uint8_t *buf, int16_t sqlcode,
                                                int16_t isamcode, const char *msg)
{
    size_t p = 0;
    uint16_t msg_len = (uint16_t)strlen(msg);

    buf[p++] = 0; buf[p++] = SQLI_SQ_ERR;
    buf[p++] = (uint8_t)(sqlcode >> 8); buf[p++] = (uint8_t)sqlcode;
    buf[p++] = (uint8_t)(isamcode >> 8); buf[p++] = (uint8_t)isamcode;
    buf[p++] = 0; buf[p++] = 0;  /* statementOffset (short mode) */
    buf[p++] = (uint8_t)(msg_len >> 8); buf[p++] = (uint8_t)msg_len;
    memcpy(buf + p, msg, msg_len);
    p += msg_len;
    if ((msg_len & 1u) != 0)
        buf[p++] = 0;

    return p;
}

static size_t build_error_response(uint8_t *buf, int16_t sqlcode, int16_t isamcode)
{
    return build_error_response_with_message(buf, sqlcode, isamcode, "test error");
}

static size_t build_blob_chunk_response(uint8_t *buf, const uint8_t *payload, uint16_t len)
{
    size_t p = 0;
    buf[p++] = 0; buf[p++] = SQLI_SQ_BLOB;
    buf[p++] = (uint8_t)(len >> 8); buf[p++] = (uint8_t)len;
    if (len > 0 && payload != NULL) {
        memcpy(buf + p, payload, len);
        p += len;
    }
    if ((len & 1u) != 0u)
        buf[p++] = 0;
    return p;
}

void test_dispatch_describe_zero_columns(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    uint8_t resp[128];
    size_t p = 0;
    p += build_describe_response(resp + p, 0);
    p += build_done_response(resp + p, 0);

    TEST_ASSERT_EQUAL_INT((int)p, (int)write(write_fd, resp, p));
    shutdown(write_fd, SHUT_WR);
    set_nonblocking(read_fd);

    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(result);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_receive_dispatch(read_fd, result, NULL));
    TEST_ASSERT_EQUAL_INT(0, result->column_count);
    TEST_ASSERT_EQUAL_INT(0, result->rows_affected);
    TEST_ASSERT_EQUAL_INT(1, result->eof);

    sqli_result_destroy(result);
    close(read_fd);
    close(write_fd);
}

void test_dispatch_multi_row_result(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    uint8_t resp[512];
    size_t p = 0;
    p += build_describe_response(resp + p, 2);
    p += build_tuple_response_2int(resp + p, 100, 200);
    p += build_tuple_response_2int(resp + p, 101, 201);
    p += build_tuple_response_2int(resp + p, 102, 202);
    p += build_done_response(resp + p, 3);

    TEST_ASSERT_EQUAL_INT((int)p, (int)write(write_fd, resp, p));
    shutdown(write_fd, SHUT_WR);
    set_nonblocking(read_fd);

    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(result);
    /* Start with room for one row so both subsequent rows force growth. */
    result->rows_arena_cap = 8;
    result->rows_arena = malloc(result->rows_arena_cap);
    TEST_ASSERT_NOT_NULL(result->rows_arena);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_receive_dispatch(read_fd, result, NULL));
    TEST_ASSERT_EQUAL_INT(2, result->column_count);
    TEST_ASSERT_EQUAL_INT(3, result->rows_affected);
    TEST_ASSERT_EQUAL_INT(3, result->row_count);

    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(100, test_read_int(result, 0));
    TEST_ASSERT_EQUAL_INT(200, test_read_int(result, 1));

    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(101, test_read_int(result, 0));
    TEST_ASSERT_EQUAL_INT(201, test_read_int(result, 1));

    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(102, test_read_int(result, 0));
    TEST_ASSERT_EQUAL_INT(202, test_read_int(result, 1));

    TEST_ASSERT_EQUAL_INT(0, sqli_result_next(result));

    sqli_result_destroy(result);
    close(read_fd);
    close(write_fd);
}

void test_dispatch_done_exposes_generated_serial(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    uint8_t resp[128];
    size_t p = 0;
    p += build_done_response_ex(resp + p, 1, 42, 42);

    TEST_ASSERT_EQUAL_INT((int)p, (int)write(write_fd, resp, p));
    shutdown(write_fd, SHUT_WR);
    set_nonblocking(read_fd);

    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(result);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_receive_dispatch(read_fd, result, NULL));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_has_generated_serial(result));
    TEST_ASSERT_EQUAL_INT64(42, sqli_result_generated_serial(result));

    sqli_result_destroy(result);
    close(read_fd);
    close(write_fd);
}

void test_dispatch_insertdone_exposes_generated_serial8(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    uint8_t resp[128];
    size_t p = 0;
    p += build_insertdone_response(resp + p, 1234567890123LL);
    p += build_done_response(resp + p, 1);

    TEST_ASSERT_EQUAL_INT((int)p, (int)write(write_fd, resp, p));
    shutdown(write_fd, SHUT_WR);
    set_nonblocking(read_fd);

    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(result);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_receive_dispatch(read_fd, result, NULL));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_has_generated_serial8(result));
    TEST_ASSERT_EQUAL_INT64(1234567890123LL, sqli_result_generated_serial8(result));

    sqli_result_destroy(result);
    close(read_fd);
    close(write_fd);
}

void test_get_bytes_fetchblob_roundtrip(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_conn_t *conn = calloc(1, sizeof(*conn));
    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(conn);
    TEST_ASSERT_NOT_NULL(result);

    conn->state = SQLI_CONN_READY;
    conn->socket_fd = write_fd;
    conn->read_buf_cap = 4096;
    conn->read_buf = malloc(conn->read_buf_cap);
    TEST_ASSERT_NOT_NULL(conn->read_buf);

    result->owner_conn = conn;
    result->stmt_id = 7;
    result->column_count = 1;
    result->columns = calloc(1, sizeof(*result->columns));
    TEST_ASSERT_NOT_NULL(result->columns);
    result->columns[0].type = SQLI_TYPE_BYTE;
    result->columns[0].col_start_pos = 0;
    result->columns[0].encoded_length = 7;
    result->row_count = 1;
    result->cursor = 0;
    result->current_row = 0;
    result->tuple_len = 7;
    result->tuple_buffer = malloc(result->tuple_len);
    TEST_ASSERT_NOT_NULL(result->tuple_buffer);
    /* len16 + descriptor payload */
    result->tuple_buffer[0] = 0;
    result->tuple_buffer[1] = 5;
    result->tuple_buffer[2] = 1;
    result->tuple_buffer[3] = 2;
    result->tuple_buffer[4] = 3;
    result->tuple_buffer[5] = 4;
    result->tuple_buffer[6] = 5;

    uint8_t resp[128];
    size_t p = 0;
    const uint8_t payload[] = {'a', 'b', 'c'};
    p += build_blob_chunk_response(resp + p, payload, (uint16_t)sizeof(payload));
    p += build_done_response(resp + p, 0);
    resp[p++] = 0; resp[p++] = SQLI_SQ_EOT;
    TEST_ASSERT_EQUAL_INT((int)p, (int)write(read_fd, resp, p));

    uint8_t out[8] = {0};
    size_t out_len = sizeof(out);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_prepare_row_cache(result));
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_bytes(result, 0, out, out_len, &out_len, &(bool){false}));
    TEST_ASSERT_EQUAL_UINT32(3u, (uint32_t)out_len);
    TEST_ASSERT_EQUAL_UINT8('a', out[0]);
    TEST_ASSERT_EQUAL_UINT8('b', out[1]);
    TEST_ASSERT_EQUAL_UINT8('c', out[2]);

    uint8_t wire[32] = {0};
    ssize_t wn = read(read_fd, wire, sizeof(wire));
    TEST_ASSERT_TRUE(wn >= 11);
    TEST_ASSERT_EQUAL_UINT8(0, wire[0]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_ID, wire[1]);
    TEST_ASSERT_EQUAL_UINT8(0, wire[2]);
    TEST_ASSERT_EQUAL_UINT8(7, wire[3]);
    TEST_ASSERT_EQUAL_UINT8(0, wire[4]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_FETCHBLOB, wire[5]);

    free(result->tuple_buffer);
    sqli_result_destroy(result);
    free(conn->read_buf);
    free(conn);
    close(read_fd);
    close(write_fd);
}

static int test_empty_blob_stream_cb(const uint8_t *chunk, size_t chunk_len, void *ctx)
{
    (void)chunk;
    (void)chunk_len;
    int *invocations = (int *)ctx;
    if (invocations != NULL)
        (*invocations)++;
    return 0;
}

static ssize_t test_drain_socket(int fd, void *buf, size_t max_len, int timeout_ms)
{
    struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
    if (poll(&pfd, 1, timeout_ms) > 0 && (pfd.revents & POLLIN))
        return read(fd, buf, max_len);
    return 0;
}

void test_get_bytes_empty_blob_returns_zero(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_conn_t *conn = calloc(1, sizeof(*conn));
    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(conn);
    TEST_ASSERT_NOT_NULL(result);

    conn->state = SQLI_CONN_READY;
    conn->socket_fd = write_fd;
    conn->read_buf_cap = 4096;
    conn->read_buf = malloc(conn->read_buf_cap);
    TEST_ASSERT_NOT_NULL(conn->read_buf);

    result->owner_conn = conn;
    result->stmt_id = 9;
    result->column_count = 1;
    result->columns = calloc(1, sizeof(*result->columns));
    TEST_ASSERT_NOT_NULL(result->columns);
    result->columns[0].type = SQLI_TYPE_BYTE;
    result->columns[0].col_start_pos = 0;
    result->columns[0].encoded_length = 7;
    result->row_count = 1;
    result->cursor = 0;
    result->current_row = 0;
    result->tuple_len = 7;
    result->tuple_buffer = malloc(result->tuple_len);
    TEST_ASSERT_NOT_NULL(result->tuple_buffer);
    /* 5-byte locator payload */
    result->tuple_buffer[0] = 0;
    result->tuple_buffer[1] = 5;
    result->tuple_buffer[2] = 0xAA;
    result->tuple_buffer[3] = 0xBB;
    result->tuple_buffer[4] = 0xCC;
    result->tuple_buffer[5] = 0xDD;
    result->tuple_buffer[6] = 0xEE;

    /* Preload server response: SQ_DONE with 0 bytes + SQ_EOT (empty LOB, no SQ_BLOB chunks) */
    uint8_t resp[128];
    size_t p = 0;
    p += build_done_response(resp + p, 0);
    resp[p++] = 0; resp[p++] = SQLI_SQ_EOT;
    TEST_ASSERT_EQUAL_INT((int)p, (int)write(read_fd, resp, p));

    /* 1. sqli_result_get_bytes with 1-byte buffer must return 0 bytes, not locator bytes */
    uint8_t out[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    size_t out_len = 1;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_prepare_row_cache(result));
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_bytes(result, 0, out, out_len, &out_len, &(bool){false}));
    TEST_ASSERT_EQUAL_UINT32(0u, (uint32_t)out_len);
    TEST_ASSERT_EQUAL_UINT8(0xFF, out[0]);

    /* Drain FETCHBLOB request sent on the wire */
    uint8_t wire[64] = {0};
    TEST_ASSERT_TRUE(test_drain_socket(read_fd, wire, sizeof(wire), 500) > 0);

    /* 2. sqli_result_get_string_len on empty legacy TEXT */
    p = 0;
    p += build_done_response(resp + p, 0);
    resp[p++] = 0; resp[p++] = SQLI_SQ_EOT;
    TEST_ASSERT_EQUAL_INT((int)p, (int)write(read_fd, resp, p));

    result->columns[0].type = SQLI_TYPE_TEXT;
    result->columns[0].encoded_length = 56;
    free(result->tuple_buffer);
    result->tuple_len = 56;
    result->tuple_buffer = calloc(1, 56);
    TEST_ASSERT_NOT_NULL(result->tuple_buffer);

    char str_out[16];
    memset(str_out, 'X', sizeof(str_out));
    size_t str_len = sizeof(str_out);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_prepare_row_cache(result));
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_string_len(result, 0, str_out, str_len, &str_len, &(bool){false}));
    TEST_ASSERT_EQUAL_UINT32(1u, (uint32_t)str_len);
    TEST_ASSERT_EQUAL_INT('\0', str_out[0]);

    TEST_ASSERT_TRUE(test_drain_socket(read_fd, wire, sizeof(wire), 500) > 0);

    /* 3. sqli_result_get_string on empty LOB */
    p = 0;
    p += build_done_response(resp + p, 0);
    resp[p++] = 0; resp[p++] = SQLI_SQ_EOT;
    TEST_ASSERT_EQUAL_INT((int)p, (int)write(read_fd, resp, p));

    const char *s = sqli_result_get_string(result, 0);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_STRING("", s);

    TEST_ASSERT_TRUE(test_drain_socket(read_fd, wire, sizeof(wire), 500) > 0);

    free(result->tuple_buffer);
    sqli_result_destroy(result);
    free(conn->read_buf);
    free(conn);
    close(read_fd);
    close(write_fd);
}

void test_stream_bytes_empty_blob_no_callback(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_conn_t *conn = calloc(1, sizeof(*conn));
    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(conn);
    TEST_ASSERT_NOT_NULL(result);

    conn->state = SQLI_CONN_READY;
    conn->socket_fd = write_fd;
    conn->read_buf_cap = 4096;
    conn->read_buf = malloc(conn->read_buf_cap);
    TEST_ASSERT_NOT_NULL(conn->read_buf);

    result->owner_conn = conn;
    result->stmt_id = 11;
    result->column_count = 1;
    result->columns = calloc(1, sizeof(*result->columns));
    TEST_ASSERT_NOT_NULL(result->columns);
    result->columns[0].type = SQLI_TYPE_BYTE;
    result->columns[0].col_start_pos = 0;
    result->columns[0].encoded_length = 7;
    result->row_count = 1;
    result->cursor = 0;
    result->current_row = 0;
    result->tuple_len = 7;
    result->tuple_buffer = malloc(result->tuple_len);
    TEST_ASSERT_NOT_NULL(result->tuple_buffer);
    result->tuple_buffer[0] = 0;
    result->tuple_buffer[1] = 5;
    result->tuple_buffer[2] = 1;
    result->tuple_buffer[3] = 2;
    result->tuple_buffer[4] = 3;
    result->tuple_buffer[5] = 4;
    result->tuple_buffer[6] = 5;

    /* Preload server response: SQ_DONE + SQ_EOT */
    uint8_t resp[128];
    size_t p = 0;
    p += build_done_response(resp + p, 0);
    resp[p++] = 0; resp[p++] = SQLI_SQ_EOT;
    TEST_ASSERT_EQUAL_INT((int)p, (int)write(read_fd, resp, p));

    int callback_count = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_stream_bytes(result, 0, 1024,
                                                           test_empty_blob_stream_cb,
                                                           &callback_count));
    TEST_ASSERT_EQUAL_INT(0, callback_count);

    uint8_t wire[64] = {0};
    TEST_ASSERT_TRUE(test_drain_socket(read_fd, wire, sizeof(wire), 500) > 0);

    free(result->tuple_buffer);
    sqli_result_destroy(result);
    free(conn->read_buf);
    free(conn);
    close(read_fd);
    close(write_fd);
}

void test_dispatch_error_response(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    uint8_t resp[256];
    size_t p = 0;
    p += build_error_response(resp + p, -100, 0);

    TEST_ASSERT_EQUAL_INT((int)p, (int)write(write_fd, resp, p));
    shutdown(write_fd, SHUT_WR);
    set_nonblocking(read_fd);

    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(result);
    TEST_ASSERT_EQUAL_INT(SQLI_PROTO_ERROR, sqli_receive_dispatch(read_fd, result, NULL));
    TEST_ASSERT_EQUAL_INT(-100, result->error_code);
    TEST_ASSERT_EQUAL_INT(1, result->eof);

    sqli_result_destroy(result);
    close(read_fd);
    close(write_fd);
}

void test_dispatch_error_response_sets_error_info(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    uint8_t resp[256];
    size_t p = 0;
    p += build_error_response(resp + p, -908, 149);

    TEST_ASSERT_EQUAL_INT((int)p, (int)write(write_fd, resp, p));
    shutdown(write_fd, SHUT_WR);
    set_nonblocking(read_fd);

    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(result);

    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    set_error_context(&conn, "query/execute_recv", SQLI_SQ_EXECUTE);

    TEST_ASSERT_EQUAL_INT(SQLI_PROTO_ERROR, sqli_receive_dispatch(read_fd, result, &conn));
    TEST_ASSERT_EQUAL_INT(-908, conn.error_info.sqlcode);
    TEST_ASSERT_EQUAL_INT(149, conn.error_info.isamcode);
    TEST_ASSERT_EQUAL_INT(SQLI_SQ_ERR, conn.error_info.opcode);
    TEST_ASSERT_EQUAL_STRING("SQ_ERR", conn.error_info.opcode_name);
    TEST_ASSERT_EQUAL_STRING("query/execute_recv", conn.error_info.context);
    TEST_ASSERT_TRUE(strstr(conn.error_info.sql_message, "database server") != NULL ||
                     strstr(conn.error_info.sql_message, "Socket connection") != NULL);
    TEST_ASSERT_NOT_NULL(strstr(conn.error_info.isam_message, "daemon is no longer running"));
    TEST_ASSERT_NOT_NULL(strstr(sqli_error(&conn), "SQLCODE -908"));

    sqli_result_destroy(result);
    close(read_fd);
    close(write_fd);
}

void test_dispatch_error_response_drains_truncated_string(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    char long_msg[700];
    memset(long_msg, 'x', sizeof(long_msg) - 1);
    long_msg[sizeof(long_msg) - 1] = '\0';

    uint8_t resp[1024];
    size_t p = 0;
    p += build_error_response_with_message(resp + p, -100, 0, long_msg);
    resp[p++] = 0;
    resp[p++] = SQLI_SQ_EOT;

    TEST_ASSERT_EQUAL_INT((int)p, (int)write(write_fd, resp, p));
    shutdown(write_fd, SHUT_WR);
    set_nonblocking(read_fd);

    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(result);
    TEST_ASSERT_EQUAL_INT(SQLI_PROTO_ERROR, sqli_receive_dispatch(read_fd, result, NULL));

    /* Trailing SQ_EOT is drained by receive_error(), so socket should be at EOF */
    uint8_t next[2] = {0};
    TEST_ASSERT_EQUAL_INT(0, (int)read(read_fd, next, sizeof(next)));

    sqli_result_destroy(result);
    close(read_fd);
    close(write_fd);
}

void test_dispatch_unknown_opcode_sets_diagnostics(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    uint8_t resp[] = {
        0x04, 0x71, /* unknown opcode 1137 */
        0x00, SQLI_SQ_EOT
    };
    TEST_ASSERT_EQUAL_INT((int)sizeof(resp), (int)write(write_fd, resp, sizeof(resp)));
    shutdown(write_fd, SHUT_WR);
    set_nonblocking(read_fd);

    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(result);

    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    set_error_context(&conn, "query/execute_recv", SQLI_SQ_EXECUTE);

    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_receive_dispatch(read_fd, result, &conn));
    TEST_ASSERT_EQUAL_INT(1, conn.error_info.has_error);
    TEST_ASSERT_EQUAL_INT(SQLI_PROTO_ERROR, conn.error_info.status);
    TEST_ASSERT_EQUAL_INT(1137, conn.error_info.unknown_opcode);
    TEST_ASSERT_EQUAL_INT(1, (int)conn.error_info.unknown_opcode_count);
    TEST_ASSERT_EQUAL_INT(1137, conn.error_info.opcode);
    TEST_ASSERT_NOT_NULL(strstr(conn.error_info.message, "Unknown SQLI opcode 1137"));

    sqli_result_destroy(result);
    close(read_fd);
    close(write_fd);
}

void test_dispatch_reassoc_is_ignored(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    /* Send SQ_REASSOC (86), then SQ_DONE, then SQ_EOT (12) */
    uint8_t resp[64];
    size_t p = 0;
    resp[p++] = 0; resp[p++] = SQLI_SQ_REASSOC;
    p += build_done_response(resp + p, 1);
    resp[p++] = 0; resp[p++] = SQLI_SQ_EOT;

    TEST_ASSERT_EQUAL_INT((int)p, (int)write(write_fd, resp, p));
    shutdown(write_fd, SHUT_WR);
    set_nonblocking(read_fd);

    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(result);

    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_receive_dispatch(read_fd, result, NULL));
    TEST_ASSERT_EQUAL_INT(1, result->saw_done);
    TEST_ASSERT_EQUAL_INT(1, (int)result->rows_affected);

    sqli_result_destroy(result);
    close(read_fd);
    close(write_fd);
}

void test_dispatch_unknown_opcode_strict_mode_fails(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    uint8_t resp[] = {
        0x04, 0x71, /* unknown opcode 1137 */
        0x00, SQLI_SQ_EOT
    };
    TEST_ASSERT_EQUAL_INT((int)sizeof(resp), (int)write(write_fd, resp, sizeof(resp)));
    shutdown(write_fd, SHUT_WR);
    set_nonblocking(read_fd);

    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(result);

    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.strict_protocol = 1;
    set_error_context(&conn, "query/execute_recv", SQLI_SQ_EXECUTE);

    TEST_ASSERT_EQUAL_INT(SQLI_PROTO_ERROR, sqli_receive_dispatch(read_fd, result, &conn));
    TEST_ASSERT_EQUAL_INT(1, conn.error_info.has_error);
    TEST_ASSERT_EQUAL_INT(1137, conn.error_info.unknown_opcode);

    sqli_result_destroy(result);
    close(read_fd);
    close(write_fd);
}

void test_dispatch_execute_fetch_waits_past_empty_eot_groups(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    uint8_t resp[128];
    size_t p = 0;
    resp[p++] = 0; resp[p++] = SQLI_SQ_EOT;
    resp[p++] = 0; resp[p++] = SQLI_SQ_EOT;
    p += build_tuple_response_2int(resp + p, 7, 9);
    p += build_done_response(resp + p, 1);
    resp[p++] = 0; resp[p++] = SQLI_SQ_EOT;

    TEST_ASSERT_EQUAL_INT((int)p, (int)write(write_fd, resp, p));
    shutdown(write_fd, SHUT_WR);
    set_nonblocking(read_fd);

    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(result);
    result->column_count = 2;
    result->columns = calloc(2, sizeof(*result->columns));
    TEST_ASSERT_NOT_NULL(result->columns);
    result->columns[0].type = SQLI_TYPE_INT;
    result->columns[0].col_start_pos = 0;
    result->columns[0].encoded_length = 4;
    result->columns[1].type = SQLI_TYPE_INT;
    result->columns[1].col_start_pos = 4;
    result->columns[1].encoded_length = 4;
    result->cursor = -1;
    result->current_row = -1;

    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    set_error_context(&conn, "execute/fetch_recv", SQLI_SQ_NFETCH);

    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_receive_dispatch(read_fd, result, &conn));
    TEST_ASSERT_EQUAL_INT(1, result->row_count);
    TEST_ASSERT_EQUAL_INT(1, result->rows_affected);
    TEST_ASSERT_EQUAL_INT(1, result->eof);
    TEST_ASSERT_EQUAL_INT(1, sqli_result_next(result));
    TEST_ASSERT_EQUAL_INT(7, test_read_int(result, 0));
    TEST_ASSERT_EQUAL_INT(9, test_read_int(result, 1));

    sqli_result_destroy(result);
    close(read_fd);
    close(write_fd);
}

void test_error_classify_network_retryable_sqlcode(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.error_info.has_error = 1;
    conn.error_info.status = SQLI_PROTO_ERROR;
    conn.error_info.sqlcode = -908;

    sqli_error_class klass = SQLI_ERROR_CLASS_NONE;
    bool retryable = false;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_error_classify(&conn, &klass, &retryable));
    TEST_ASSERT_EQUAL_INT(SQLI_ERROR_CLASS_NETWORK, klass);
    TEST_ASSERT_EQUAL_INT(1, retryable);
    TEST_ASSERT_EQUAL_INT(1, sqli_error_is_retryable(&conn));
}

void test_error_classify_auth_not_retryable(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.error_info.has_error = 1;
    conn.error_info.status = SQLI_AUTH_FAIL;
    conn.error_info.sqlcode = -23101;

    sqli_error_class klass = SQLI_ERROR_CLASS_NONE;
    bool retryable = true;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_error_classify(&conn, &klass, &retryable));
    TEST_ASSERT_EQUAL_INT(SQLI_ERROR_CLASS_AUTH, klass);
    TEST_ASSERT_EQUAL_INT(0, retryable);
    TEST_ASSERT_EQUAL_INT(0, sqli_error_is_retryable(&conn));
}

void test_error_classify_protocol_unknown_opcode_not_retryable(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.error_info.has_error = 1;
    conn.error_info.status = SQLI_PROTO_ERROR;
    conn.error_info.unknown_opcode = 1137;

    sqli_error_class klass = SQLI_ERROR_CLASS_NONE;
    bool retryable = true;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_error_classify(&conn, &klass, &retryable));
    TEST_ASSERT_EQUAL_INT(SQLI_ERROR_CLASS_PROTOCOL, klass);
    TEST_ASSERT_EQUAL_INT(0, retryable);
}

void test_error_classify_generic_transport_message_retryable(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.error_info.has_error = 1;
    conn.error_info.status = SQLI_ERR;
    strncpy(conn.error_info.context, "connect/tcp", sizeof(conn.error_info.context) - 1);
    strncpy(conn.error_info.message, "TCP connection failed", sizeof(conn.error_info.message) - 1);

    sqli_error_class klass = SQLI_ERROR_CLASS_NONE;
    bool retryable = false;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_error_classify(&conn, &klass, &retryable));
    TEST_ASSERT_EQUAL_INT(SQLI_ERROR_CLASS_NETWORK, klass);
    TEST_ASSERT_EQUAL_INT(1, retryable);
    TEST_ASSERT_EQUAL_INT(1, sqli_error_is_retryable(&conn));
}

void test_retry_recommend_network_backoff(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.error_info.has_error = 1;
    conn.error_info.status = SQLI_IO_ERROR;

    bool should_retry = false;
    uint32_t delay_ms = 0;

    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_retry_recommend(&conn, 0, &should_retry, &delay_ms));
    TEST_ASSERT_EQUAL_INT(1, should_retry);
    TEST_ASSERT_EQUAL_UINT32(250, delay_ms);

    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_retry_recommend(&conn, 3, &should_retry, &delay_ms));
    TEST_ASSERT_EQUAL_INT(1, should_retry);
    TEST_ASSERT_EQUAL_UINT32(2000, delay_ms);
}

void test_retry_recommend_nonretryable_auth(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.error_info.has_error = 1;
    conn.error_info.status = SQLI_AUTH_FAIL;

    bool should_retry = true;
    uint32_t delay_ms = 999;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_retry_recommend(&conn, 0, &should_retry, &delay_ms));
    TEST_ASSERT_EQUAL_INT(0, should_retry);
    TEST_ASSERT_EQUAL_UINT32(0, delay_ms);
}

void test_query_with_retry_retries_on_retryable_error(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.state = SQLI_CONN_READY;
    conn.socket_fd = -1; /* force send failure -> retryable transport message */

    sqli_result_t *result = (sqli_result_t *)0x1;
    uint64_t t0 = monotonic_ms();
    sqli_status rc = sqli_query_with_retry(&conn, "SELECT 1", 1, &result);
    uint64_t t1 = monotonic_ms();

    TEST_ASSERT_EQUAL_INT(SQLI_IO_ERROR, rc);
    TEST_ASSERT_NULL(result);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(200, t1 - t0);
}

void test_query_with_retry_nonreadonly_does_not_retry(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.state = SQLI_CONN_READY;
    conn.socket_fd = -1; /* force send failure */

    sqli_result_t *result = NULL;
    uint64_t t0 = monotonic_ms();
    sqli_status rc = sqli_query_with_retry(&conn, "INSERT INTO t VALUES (1)", 3, &result);
    uint64_t t1 = monotonic_ms();

    TEST_ASSERT_EQUAL_INT(SQLI_IO_ERROR, rc);
    TEST_ASSERT_NULL(result);
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(150, t1 - t0);
}

struct query_peer {
    int fd;
    bool omit_describe;
    unsigned opens, fetches, closes, releases, executes;
    bool failed;
};

static void *serve_query(void *arg)
{
    struct query_peer *peer = arg;
    uint8_t request[256], reply[256];
    for (;;) {
        /* These fixed requests contain no EOT sequence in their payloads. */
        size_t used = 0;
        do {
            if (used == sizeof(request)) goto fail;
            ssize_t n = read(peer->fd, request + used, 1);
            if (n == 0 && used == 0) return NULL;
            if (n != 1) goto fail;
            ++used;
        } while (used < 2 || request[used - 2] != 0 || request[used - 1] != SQLI_SQ_EOT);

        size_t length = 0;
        if (request[1] == SQLI_SQ_PREPARE) {
            if (!peer->omit_describe) {
                length = build_describe_response(reply, 2);
                reply[3] = 2; /* SELECT */
                reply[5] = 0; /* Valid server statement ID. */
            }
            length += build_done_response(reply + length, 0);
        } else {
            if (used < 8 || request[1] != SQLI_SQ_ID || request[2] || request[3]) goto fail;
            switch (request[5]) {
            case 3: /* CURNAME precedes OPEN */
                ++peer->opens;
                break;
            case SQLI_SQ_NFETCH:
                if (peer->fetches++ == 0)
                    length = build_tuple_response_2int(reply, 42, 0);
                length += build_done_response(reply + length, 1);
                break;
            case SQLI_SQ_CLOSE: ++peer->closes; break;
            case SQLI_SQ_RELEASE: ++peer->releases; break;
            case SQLI_SQ_EXECUTE: ++peer->executes; goto fail;
            default: goto fail;
            }
        }
        reply[length++] = 0;
        reply[length++] = SQLI_SQ_EOT;
        if (send(peer->fd, reply, length, MSG_NOSIGNAL) != (ssize_t)length) goto fail;
    }
fail:
    peer->failed = true;
    shutdown(peer->fd, SHUT_RDWR);
    return NULL;
}

static void check_query_prepare(bool stream, bool omit_describe)
{
    int client, server;
    TEST_ASSERT_EQUAL_INT(0, create_socket_pair(&client, &server));
    sqli_conn_t *conn = NULL;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_create(&conn));
    conn->socket_fd = client;
    conn->state = SQLI_CONN_READY;
    conn->autocommit = true;
    uint8_t stale[32];
    size_t size = build_done_response(stale, 0);
    stale[size++] = 0;
    stale[size++] = SQLI_SQ_EOT;
    TEST_ASSERT_EQUAL_INT((int)size, write(server, stale, size));

    struct query_peer peer = {.fd = server, .omit_describe = omit_describe};
    pthread_t thread;
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&thread, NULL, serve_query, &peer));
    sqli_result_t *result = NULL;
    int64_t rows = 0;
    sqli_status rc = stream ? sqli_query_stream(conn, "SELECT 42", NULL, NULL, &rows) :
                              sqli_query(conn, "SELECT 42", &result);
    if (result != NULL) rows = result->row_count;
    sqli_result_destroy(result);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_conn_discard(conn));
    TEST_ASSERT_EQUAL_INT(0, pthread_join(thread, NULL));
    close(server);
    sqli_destroy(conn);
    TEST_ASSERT_FALSE(peer.failed);
    TEST_ASSERT_EQUAL_INT(omit_describe ? SQLI_PROTO_ERROR : SQLI_OK, rc);
    TEST_ASSERT_EQUAL_UINT(0, peer.executes);
    TEST_ASSERT_EQUAL_UINT(!omit_describe, peer.opens);
    TEST_ASSERT_EQUAL_UINT(!omit_describe, peer.releases);
    TEST_ASSERT_EQUAL_UINT(!omit_describe, peer.closes);
    if (!omit_describe) {
        TEST_ASSERT_TRUE(peer.fetches > 0);
        if (!stream) TEST_ASSERT_EQUAL_INT64(1, rows);
    }
}

void test_query_select_closes_once_and_destroy_sends_nothing(void)
{
    check_query_prepare(false, false);
    check_query_prepare(true, false);
    check_query_prepare(false, true);
    check_query_prepare(true, true);
}

void test_send_eot(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_send_eot(write_fd));

    uint8_t buf[2] = {0};
    TEST_ASSERT_EQUAL_INT(2, (int)recv(read_fd, buf, 2, 0));
    TEST_ASSERT_EQUAL_UINT8(0, buf[0]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_EOT, buf[1]);

    close(read_fd);
    close(write_fd);
}

void test_send_command_sql(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.socket_fd = write_fd;

    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_send_prepare(&conn, "SELECT 1"));

    uint8_t buf[64] = {0};
    int n = (int)recv(read_fd, buf, sizeof(buf), 0);
    TEST_ASSERT_GREATER_THAN_INT(0, n);
    TEST_ASSERT_EQUAL_UINT8(0, buf[0]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_PREPARE, buf[1]);

    close(read_fd);
    close(write_fd);
}

void test_send_command_null(void)
{
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_send_prepare(NULL, "SELECT 1"));
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_send_prepare(NULL, NULL));
}

void test_send_fetch_bool_does_not_send_ret_type(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.column_count = 1;
    result.columns = calloc(1, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_BOOL;
    result.columns[0].encoded_length = 1;

    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_send_fetch(write_fd, 0x1234, &result));

    uint8_t buf[64];
    int n = (int)recv(read_fd, buf, sizeof(buf), 0);
    TEST_ASSERT_GREATER_THAN_INT(0, n);
    TEST_ASSERT_EQUAL_INT(14, n);
    TEST_ASSERT_EQUAL_UINT8(0, buf[0]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_ID, buf[1]);
    TEST_ASSERT_EQUAL_UINT8(0x12, buf[2]);
    TEST_ASSERT_EQUAL_UINT8(0x34, buf[3]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[4]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_NFETCH, buf[5]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[12]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_EOT, buf[13]);

    free(result.columns);
    close(read_fd);
    close(write_fd);
}

void test_send_fetch_varchar_sends_ret_type(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.column_count = 1;
    result.columns = calloc(1, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_VARCHAR;
    result.columns[0].encoded_length = 64;

    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_send_fetch(write_fd, 0x1234, &result));

    uint8_t buf[96];
    int n = (int)recv(read_fd, buf, sizeof(buf), 0);
    TEST_ASSERT_GREATER_THAN_INT(0, n);
    TEST_ASSERT_EQUAL_INT(26, n);
    TEST_ASSERT_EQUAL_UINT8(0, buf[0]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_ID, buf[1]);
    TEST_ASSERT_EQUAL_UINT8(0x12, buf[2]);
    TEST_ASSERT_EQUAL_UINT8(0x34, buf[3]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[4]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_RET_TYPE, buf[5]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[10]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_TYPE_VARCHAR, buf[11]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[22]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_EOT, buf[25]);

    free(result.columns);
    close(read_fd);
    close(write_fd);
}

void test_send_open_forward_cursor(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    TEST_ASSERT_EQUAL_INT(SQLI_OK,
                          sqli_send_open(write_fd, 0x1234,
                                         SQLI_CURSOR_FORWARD_ONLY,
                                         SQLI_CURSOR_CLOSE_AT_COMMIT));

    uint8_t buf[64];
    int n = (int)recv(read_fd, buf, sizeof(buf), 0);
    TEST_ASSERT_GREATER_THAN_INT(0, n);
    TEST_ASSERT_EQUAL_UINT8(0, buf[0]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_ID, buf[1]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[n - 2]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_EOT, buf[n - 1]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[n - 4]);
    TEST_ASSERT_EQUAL_UINT8(6, buf[n - 3]); /* SQ_OPEN */

    close(read_fd);
    close(write_fd);
}

void test_send_open_scroll_hold_cursor(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    TEST_ASSERT_EQUAL_INT(SQLI_OK,
                          sqli_send_open(write_fd, 0x1234,
                                         SQLI_CURSOR_SCROLL_INSENSITIVE,
                                         SQLI_CURSOR_HOLD_OVER_COMMIT));

    uint8_t buf[96];
    int n = (int)recv(read_fd, buf, sizeof(buf), 0);
    TEST_ASSERT_GREATER_THAN_INT(0, n);
    TEST_ASSERT_GREATER_THAN_INT(28, n);

    /* Tail should contain SQ_SCROLL, SQ_HOLD, SQ_OPEN, SQ_EOT in order. */
    TEST_ASSERT_EQUAL_UINT8(0, buf[n - 8]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_SCROLL, buf[n - 7]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[n - 6]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_HOLD, buf[n - 5]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[n - 4]);
    TEST_ASSERT_EQUAL_UINT8(6, buf[n - 3]); /* SQ_OPEN */
    TEST_ASSERT_EQUAL_UINT8(0, buf[n - 2]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_EOT, buf[n - 1]);

    close(read_fd);
    close(write_fd);
}

void test_send_scroll_fetch_varchar_sends_sfetch(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.column_count = 1;
    result.columns = calloc(1, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_VARCHAR;
    result.columns[0].encoded_length = 64;

    TEST_ASSERT_EQUAL_INT(SQLI_OK,
                          sqli_send_scroll_fetch(write_fd, 0x1234, &result, 1, 7));

    uint8_t buf[128];
    int n = (int)recv(read_fd, buf, sizeof(buf), 0);
    TEST_ASSERT_GREATER_THAN_INT(0, n);
    TEST_ASSERT_EQUAL_UINT8(0, buf[0]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_ID, buf[1]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[4]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_RET_TYPE, buf[5]);

    TEST_ASSERT_EQUAL_UINT8(0, buf[16]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_SFETCH, buf[17]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[18]);  /* scroll_type hi */
    TEST_ASSERT_EQUAL_UINT8(1, buf[19]);  /* scroll_type lo */
    TEST_ASSERT_EQUAL_UINT8(0, buf[20]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[21]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[22]);
    TEST_ASSERT_EQUAL_UINT8(7, buf[23]);  /* index */
    TEST_ASSERT_EQUAL_UINT8(0, buf[n - 2]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_EOT, buf[n - 1]);

    free(result.columns);
    close(read_fd);
    close(write_fd);
}

void test_result_destroy_null(void)
{
    sqli_result_destroy(NULL);
}

void test_result_columns_null(void)
{
    TEST_ASSERT_EQUAL_INT(0, sqli_result_columns(NULL));
}

void test_result_rows_null(void)
{
    TEST_ASSERT_EQUAL_INT64(0, sqli_result_rows_affected(NULL));
}

void test_result_next_null(void)
{
    TEST_ASSERT_EQUAL_INT(0, sqli_result_next(NULL));
}

void test_result_scroll_navigation(void)
{
    sqli_result_t result;
    memset(&result, 0, sizeof(result));

    uint8_t row0[] = {1, 'a'};
    uint8_t row1[] = {1, 'b'};
    uint8_t row2[] = {1, 'c'};
    uint8_t *rows[] = {row0, row1, row2};
    size_t lens[] = {sizeof(row0), sizeof(row1), sizeof(row2)};

    result.rows = rows;
    result.row_lens = lens;
    result.row_count = 3;
    result.column_count = 1;
    result.columns = calloc(1, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_VARCHAR;
    result.columns[0].col_start_pos = 0;
    result.columns[0].encoded_length = 8;
    result.cursor = -1;
    result.current_row = -1;

    TEST_ASSERT_TRUE(sqli_result_first(&result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_row_number(&result));

    TEST_ASSERT_TRUE(sqli_result_last(&result));
    TEST_ASSERT_EQUAL_INT(3, sqli_result_row_number(&result));

    TEST_ASSERT_TRUE(sqli_result_previous(&result));
    TEST_ASSERT_EQUAL_INT(2, sqli_result_row_number(&result));

    TEST_ASSERT_TRUE(sqli_result_absolute(&result, 1));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_row_number(&result));

    TEST_ASSERT_TRUE(sqli_result_relative(&result, 2));
    TEST_ASSERT_EQUAL_INT(3, sqli_result_row_number(&result));

    TEST_ASSERT_FALSE(sqli_result_absolute(&result, 0));
    TEST_ASSERT_FALSE(sqli_result_relative(&result, 1));

    result.rows = NULL;
    result.row_lens = NULL;
    sqli_result_cleanup(&result);
}

void test_result_first_scroll_refetches_with_sfetch_absolute(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    /* Preload server response for SQ_SFETCH: one VARCHAR row "z" + DONE. */
    uint8_t resp[] = {
        0, SQLI_SQ_TUPLE,
        0, 0,              /* warnings */
        0, 0, 0, 2,        /* tuple_size */
        1, 'z',            /* VARCHAR(1) */
        0, SQLI_SQ_DONE,
        0, 0,              /* warnings */
        0, 0, 0, 1,        /* rows_affected */
        0, 0, 0, 1,        /* rowid */
        0, 0, 0, 0         /* sqlerrd1 */
    };
    TEST_ASSERT_EQUAL_INT((int)sizeof(resp),
                          (int)write(read_fd, resp, sizeof(resp)));

    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.socket_fd = write_fd;
    conn.state = SQLI_CONN_READY;

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.owner_conn = &conn;
    result.cursor_type = SQLI_CURSOR_SCROLL_INSENSITIVE;
    result.statement_type = 2; /* SELECT */
    result.stmt_id = 0x1234;
    result.column_count = 1;
    result.columns = calloc(1, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_VARCHAR;
    result.columns[0].encoded_length = 8;
    result.columns[0].col_start_pos = 0;

    TEST_ASSERT_TRUE(sqli_result_first(&result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("z", sqli_result_get_string(&result, 0));

    uint8_t sent[128];
    int n = (int)recv(read_fd, sent, sizeof(sent), 0);
    TEST_ASSERT_GREATER_THAN_INT(0, n);
    int found_sfetch = 0;
    for (int i = 0; i + 7 < n; i++) {
        if (sent[i] == 0 && sent[i + 1] == SQLI_SQ_SFETCH &&
            sent[i + 2] == 0 && sent[i + 3] == 6 &&
            sent[i + 4] == 0 && sent[i + 5] == 0 &&
            sent[i + 6] == 0 && sent[i + 7] == 1) {
            found_sfetch = 1;
            break;
        }
    }
    TEST_ASSERT_EQUAL_INT(1, found_sfetch);

    sqli_result_cleanup(&result);
    close(read_fd);
    close(write_fd);
}

void test_result_get_string_cp1252_to_utf8_iconv(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.client_locale = "en_US.utf8";
    conn.db_locale = "de_DE.CP1252";

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.owner_conn = &conn;
    result.column_count = 1;
    result.current_row = 0;

    result.columns = calloc(1, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_VARCHAR;

    static const uint8_t tuple[] = {
        18,                          /* VARCHAR length */
        'Z', 0xE4, 'h', 'l', 'l', 'i', 's', 't', 'e', 'n',
        ' ', 'u', 'p', 'd', 'a', 't', 'e', 'n'
    };
    result.tuple_buffer = (uint8_t *)tuple;
    result.tuple_len = sizeof(tuple);

    const char *out = sqli_result_get_string(&result, 0);
    TEST_ASSERT_NOT_NULL(out);
    TEST_ASSERT_EQUAL_STRING("Z\xC3\xA4hllisten updaten", out);

    sqli_result_cleanup(&result);
    sqli_charset_decoder_close(&conn.decode_cs);
}

void test_result_destroy_skips_close_when_stmt_invalid(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_conn_t *conn = calloc(1, sizeof(*conn));
    sqli_result_t *result = calloc(1, sizeof(*result));
    TEST_ASSERT_NOT_NULL(conn);
    TEST_ASSERT_NOT_NULL(result);

    conn->state = SQLI_CONN_READY;
    conn->socket_fd = write_fd;

    result->owner_conn = conn;
    result->statement_type = 2; /* SELECT */
    result->stmt_id = -1;       /* already invalidated => no close/release */

    sqli_result_destroy(result);

    uint8_t sent[16];
    ssize_t n = recv(read_fd, sent, sizeof(sent), MSG_DONTWAIT);
    TEST_ASSERT_TRUE(n == 0 || (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)));

    free(conn);
    close(read_fd);
    close(write_fd);
}

void test_send_fetch_with_varlen_and_bool_suppresses_ret_type(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.column_count = 2;
    result.columns = calloc(2, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);

    /* Column 0: VARCHAR (variable length) */
    result.columns[0].type = SQLI_TYPE_VARCHAR;
    result.columns[0].encoded_length = 64;

    /* Column 1: BOOLEAN (extended / UDT) */
    result.columns[1].type = SQLI_TYPE_BOOL;
    result.columns[1].encoded_length = 1;

    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_send_fetch(write_fd, 0x1234, &result));

    uint8_t buf[64];
    int n = (int)recv(read_fd, buf, sizeof(buf), 0);
    TEST_ASSERT_GREATER_THAN_INT(0, n);
    /* Should only send SQ_ID (4 bytes) + SQ_NFETCH (10 bytes) = 14 bytes; NO SQ_RET_TYPE */
    TEST_ASSERT_EQUAL_INT(14, n);
    TEST_ASSERT_EQUAL_UINT8(0, buf[0]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_ID, buf[1]);
    TEST_ASSERT_EQUAL_UINT8(0x12, buf[2]);
    TEST_ASSERT_EQUAL_UINT8(0x34, buf[3]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[4]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_NFETCH, buf[5]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[12]);
    TEST_ASSERT_EQUAL_UINT8(SQLI_SQ_EOT, buf[13]);

    free(result.columns);
    close(read_fd);
    close(write_fd);
}

void test_receive_done_drains_dbopen_flags(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    /* Send DONE frame followed by SQ_DBOPEN_FLAGS (0x0000, flags 0x0001) */
    uint8_t wire[] = {
        0, SQLI_SQ_DONE,
        0, 0,                   /* warnings */
        0, 0, 0, 1,             /* rows_affected = 1 */
        0, 0, 0, 0,             /* rowid = 0 */
        0, 0, 0, 0,             /* errd1 = 0 */
        0, SQLI_SQ_DBOPEN_FLAGS,
        0, 1                    /* flags = 1 */
    };
    send(write_fd, wire, sizeof(wire), 0);

    sqli_conn_t *conn = calloc(1, sizeof(*conn));
    sqli_result_t *result = calloc(1, sizeof(*result));
    conn->socket_fd = read_fd;
    conn->state = SQLI_CONN_READY;

    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_receive_dispatch(read_fd, result, conn));
    TEST_ASSERT_TRUE(result->saw_done);

    /* Verify all bytes including SQ_DBOPEN_FLAGS were consumed */
    uint8_t dummy;
    ssize_t n = recv(read_fd, &dummy, 1, MSG_DONTWAIT);
    TEST_ASSERT_TRUE(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));

    sqli_result_cleanup(result);
    free(result);
    free(conn);
    close(read_fd);
    close(write_fd);
}

void test_result_scroll_navigation_local_buffer_transitions(void)
{
    sqli_result_t result;
    memset(&result, 0, sizeof(result));

    uint8_t r1[] = {1, 'a'};
    uint8_t r2[] = {1, 'b'};
    uint8_t r3[] = {1, 'c'};
    uint8_t r4[] = {1, 'd'};
    uint8_t r5[] = {1, 'e'};
    uint8_t *rows[] = {r1, r2, r3, r4, r5};
    size_t lens[] = {sizeof(r1), sizeof(r2), sizeof(r3), sizeof(r4), sizeof(r5)};

    result.rows = rows;
    result.row_lens = lens;
    result.row_count = 5;
    result.column_count = 1;
    result.columns = calloc(1, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_VARCHAR;
    result.columns[0].col_start_pos = 0;
    result.columns[0].encoded_length = 8;
    result.cursor = -1;
    result.current_row = -1;
    result.absolute_row_num = 0;
    result.at_before_first = true;
    result.at_after_last = false;

    /* Initially before first row */
    TEST_ASSERT_EQUAL_INT(0, sqli_result_row_number(&result));

    /* FIRST -> 1 */
    TEST_ASSERT_TRUE(sqli_result_first(&result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("a", sqli_result_get_string(&result, 0));

    /* LAST -> 5 */
    TEST_ASSERT_TRUE(sqli_result_last(&result));
    TEST_ASSERT_EQUAL_INT(5, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("e", sqli_result_get_string(&result, 0));

    /* PREVIOUS -> 4 */
    TEST_ASSERT_TRUE(sqli_result_previous(&result));
    TEST_ASSERT_EQUAL_INT(4, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("d", sqli_result_get_string(&result, 0));

    /* ABSOLUTE 2 -> 2 */
    TEST_ASSERT_TRUE(sqli_result_absolute(&result, 2));
    TEST_ASSERT_EQUAL_INT(2, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("b", sqli_result_get_string(&result, 0));

    /* RELATIVE 2 -> 4 */
    TEST_ASSERT_TRUE(sqli_result_relative(&result, 2));
    TEST_ASSERT_EQUAL_INT(4, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("d", sqli_result_get_string(&result, 0));

    /* ABSOLUTE 4 -> 4 */
    TEST_ASSERT_TRUE(sqli_result_absolute(&result, 4));
    TEST_ASSERT_EQUAL_INT(4, sqli_result_row_number(&result));

    /* RELATIVE -2 -> 2 */
    TEST_ASSERT_TRUE(sqli_result_relative(&result, -2));
    TEST_ASSERT_EQUAL_INT(2, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("b", sqli_result_get_string(&result, 0));

    /* ABSOLUTE 6 -> out of range (returns false, row 0) */
    TEST_ASSERT_FALSE(sqli_result_absolute(&result, 6));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_row_number(&result));

    /* PREVIOUS from after-last -> moves to LAST (5) */
    TEST_ASSERT_TRUE(sqli_result_previous(&result));
    TEST_ASSERT_EQUAL_INT(5, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("e", sqli_result_get_string(&result, 0));

    /* FIRST -> 1 */
    TEST_ASSERT_TRUE(sqli_result_first(&result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_row_number(&result));

    /* PREVIOUS from row 1 -> moves before-first (returns false, row 0) */
    TEST_ASSERT_FALSE(sqli_result_previous(&result));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_row_number(&result));

    /* NEXT from before-first -> moves to row 1 */
    TEST_ASSERT_TRUE(sqli_result_next(&result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("a", sqli_result_get_string(&result, 0));

    result.rows = NULL;
    result.row_lens = NULL;
    sqli_result_cleanup(&result);
}

void test_result_scroll_navigation_empty_result(void)
{
    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.row_count = 0;
    result.cursor = -1;
    result.current_row = -1;
    result.absolute_row_num = 0;
    result.at_before_first = true;
    result.at_after_last = false;

    TEST_ASSERT_FALSE(sqli_result_first(&result));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_row_number(&result));

    TEST_ASSERT_FALSE(sqli_result_last(&result));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_row_number(&result));

    TEST_ASSERT_FALSE(sqli_result_next(&result));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_row_number(&result));

    TEST_ASSERT_FALSE(sqli_result_previous(&result));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_row_number(&result));

    sqli_result_cleanup(&result);
}

void test_result_scroll_navigation_server_cursor(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.socket_fd = write_fd;
    conn.state = SQLI_CONN_READY;

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.owner_conn = &conn;
    result.cursor_type = SQLI_CURSOR_SCROLL_INSENSITIVE;
    result.statement_type = 2; /* SELECT */
    result.stmt_id = 0x42;
    result.column_count = 1;
    result.columns = calloc(1, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_VARCHAR;
    result.columns[0].encoded_length = 8;
    result.columns[0].col_start_pos = 0;

    /* 1. Preload LAST response: VARCHAR(1) "5" + DONE (rows_affected = 5) */
    uint8_t resp_last[] = {
        0, SQLI_SQ_TUPLE,
        0, 0,              /* warnings */
        0, 0, 0, 2,        /* tuple_size */
        1, '5',
        0, SQLI_SQ_DONE,
        0, 0,              /* warnings */
        0, 0, 0, 5,        /* rows_affected = 5 */
        0, 0, 0, 5,        /* rowid */
        0, 0, 0, 0         /* sqlerrd1 */
    };
    TEST_ASSERT_EQUAL_INT((int)sizeof(resp_last),
                          (int)write(read_fd, resp_last, sizeof(resp_last)));

    TEST_ASSERT_TRUE(sqli_result_last(&result));
    TEST_ASSERT_EQUAL_INT(5, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("5", sqli_result_get_string(&result, 0));

    /* Drain SFETCH request from client socket */
    uint8_t req[128];
    ssize_t n = recv(read_fd, req, sizeof(req), 0);
    TEST_ASSERT_GREATER_THAN_INT(0, n);

    /* PREVIOUS targets 4; DONE still reports the total count 5. */
    uint8_t resp_prev[] = {
        0, SQLI_SQ_TUPLE,
        0, 0,              /* warnings */
        0, 0, 0, 2,        /* tuple_size */
        1, '4',
        0, SQLI_SQ_DONE,
        0, 0,              /* warnings */
        0, 0, 0, 5,        /* total count, not absolute position */
        0, 0, 0, 4,        /* rowid */
        0, 0, 0, 0         /* sqlerrd1 */
    };
    TEST_ASSERT_EQUAL_INT((int)sizeof(resp_prev),
                          (int)write(read_fd, resp_prev, sizeof(resp_prev)));

    TEST_ASSERT_TRUE(sqli_result_previous(&result));
    TEST_ASSERT_EQUAL_INT(4, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("4", sqli_result_get_string(&result, 0));

    n = recv(read_fd, req, sizeof(req), 0);
    TEST_ASSERT_GREATER_THAN_INT(0, n);

    sqli_result_cleanup(&result);
    close(read_fd);
    close(write_fd);
}

void test_result_holdability_close_at_commit(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.commit_epoch = 0;
    conn.rollback_epoch = 0;
    conn.in_transaction = true;

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.owner_conn = &conn;
    result.holdability = SQLI_CURSOR_CLOSE_AT_COMMIT;
    result.commit_epoch = conn.commit_epoch;
    result.rollback_epoch = conn.rollback_epoch;

    uint8_t r1[] = {1, 'x'};
    uint8_t r2[] = {1, 'y'};
    uint8_t *rows[] = {r1, r2};
    size_t lens[] = {sizeof(r1), sizeof(r2)};
    result.rows = rows;
    result.row_lens = lens;
    result.row_count = 2;
    result.column_count = 1;
    result.columns = calloc(1, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_VARCHAR;
    result.columns[0].encoded_length = 8;
    result.cursor = -1;
    result.current_row = -1;
    result.absolute_row_num = 0;
    result.at_before_first = true;

    /* Before commit: first row is accessible */
    TEST_ASSERT_TRUE(sqli_result_next(&result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("x", sqli_result_get_string(&result, 0));

    /* Transaction commit simulates connection epoch bump */
    conn.commit_epoch++;
    conn.in_transaction = false;

    /* After commit: close-at-commit cursor MUST invalidate and return false */
    TEST_ASSERT_FALSE(sqli_result_next(&result));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_row_number(&result));
    TEST_ASSERT_FALSE(sqli_result_first(&result));
    TEST_ASSERT_FALSE(sqli_result_last(&result));
    TEST_ASSERT_FALSE(sqli_result_previous(&result));
    TEST_ASSERT_FALSE(sqli_result_absolute(&result, 1));
    TEST_ASSERT_FALSE(sqli_result_relative(&result, 1));

    result.rows = NULL;
    result.row_lens = NULL;
    sqli_result_cleanup(&result);
}

void test_result_holdability_hold_over_commit(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.commit_epoch = 0;
    conn.rollback_epoch = 0;
    conn.in_transaction = true;

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.owner_conn = &conn;
    result.holdability = SQLI_CURSOR_HOLD_OVER_COMMIT;
    result.commit_epoch = conn.commit_epoch;
    result.rollback_epoch = conn.rollback_epoch;

    uint8_t r1[] = {1, 'x'};
    uint8_t r2[] = {1, 'y'};
    uint8_t *rows[] = {r1, r2};
    size_t lens[] = {sizeof(r1), sizeof(r2)};
    result.rows = rows;
    result.row_lens = lens;
    result.row_count = 2;
    result.column_count = 1;
    result.columns = calloc(1, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_VARCHAR;
    result.columns[0].encoded_length = 8;
    result.cursor = -1;
    result.current_row = -1;
    result.absolute_row_num = 0;
    result.at_before_first = true;

    /* Before commit: first row is accessible */
    TEST_ASSERT_TRUE(sqli_result_next(&result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("x", sqli_result_get_string(&result, 0));

    /* Transaction commit simulates connection epoch bump */
    conn.commit_epoch++;
    conn.in_transaction = false;

    /* After commit: hold-over-commit cursor remains usable and yields row 2 */
    TEST_ASSERT_TRUE(sqli_result_next(&result));
    TEST_ASSERT_EQUAL_INT(2, sqli_result_row_number(&result));
    TEST_ASSERT_EQUAL_STRING("y", sqli_result_get_string(&result, 0));

    result.rows = NULL;
    result.row_lens = NULL;
    sqli_result_cleanup(&result);
}

void test_result_holdability_rollback_closes_all(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.commit_epoch = 0;
    conn.rollback_epoch = 0;
    conn.in_transaction = true;

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.owner_conn = &conn;
    result.holdability = SQLI_CURSOR_HOLD_OVER_COMMIT;
    result.commit_epoch = conn.commit_epoch;
    result.rollback_epoch = conn.rollback_epoch;

    uint8_t r1[] = {1, 'x'};
    uint8_t r2[] = {1, 'y'};
    uint8_t *rows[] = {r1, r2};
    size_t lens[] = {sizeof(r1), sizeof(r2)};
    result.rows = rows;
    result.row_lens = lens;
    result.row_count = 2;
    result.column_count = 1;
    result.columns = calloc(1, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_VARCHAR;
    result.columns[0].encoded_length = 8;
    result.cursor = -1;
    result.current_row = -1;
    result.absolute_row_num = 0;
    result.at_before_first = true;

    TEST_ASSERT_TRUE(sqli_result_next(&result));
    TEST_ASSERT_EQUAL_INT(1, sqli_result_row_number(&result));

    /* Rollback closes even hold-over-commit cursors */
    conn.rollback_epoch++;
    conn.in_transaction = false;

    TEST_ASSERT_FALSE(sqli_result_next(&result));
    TEST_ASSERT_EQUAL_INT(0, sqli_result_row_number(&result));

    result.rows = NULL;
    result.row_lens = NULL;
    sqli_result_cleanup(&result);
}



/* Stateful server: an exception leaves its cursor open until SQ_CLOSE.
 * Reopening without closing returns -285, matching the live SPL failure. */
typedef struct {
    int fd;
    int opens;
    int closes;
    int executes;
    int begins;
    bool fail_open;
    bool bad_request;
} routine_server_ctx;

static void *routine_server(void *arg)
{
    routine_server_ctx *ctx = arg;
    bool open = false;
    int fetches = 0;
    for (;;) {
        uint8_t req[256], resp[256];
        size_t n = 0, p = 0;
        while (n < sizeof(req)) {
            if (recv(ctx->fd, req + n, 1, 0) != 1)
                return NULL;
            n++;
            if (n >= 2 && req[n-2] == 0 && req[n-1] == SQLI_SQ_EOT)
                break;
        }
        if (n == 2 && req[1] == SQLI_SQ_EOT) {
            if (recv(ctx->fd, req + 2, 2, MSG_WAITALL) != 2 ||
                req[2] != 0 || req[3] != SQLI_SQ_BEGIN) {
                ctx->bad_request = true;
                return NULL;
            }
            ctx->begins++;
            p = build_done_response(resp, 0);
            if (send(ctx->fd, resp, p, 0) != (ssize_t)p)
                return NULL;
            continue;
        }
        if (n < 8 || req[1] != SQLI_SQ_ID) {
            ctx->bad_request = true;
            return NULL;
        }
        int command = req[5];
        if (command == 3) { /* CURNAME ... OPEN */
            ctx->opens++;
            if (open) {
                p = build_error_response(resp, -285, 0);
            } else {
                open = true;
                fetches = 0;
                if (ctx->fail_open && ctx->opens == 2)
                    p = build_error_response(resp, -746, 0);
                else
                    p = build_done_response(resp, 0);
            }
        } else if (command == SQLI_SQ_NFETCH) {
            if (!open) {
                ctx->bad_request = true;
                p = build_error_response(resp, -285, 0);
            } else if (ctx->opens == 2) {
                p = build_error_response(resp, -746, 0);
            } else {
                if (fetches++ == 0)
                    p = build_tuple_response_2int(resp, 42, 43);
                p += build_done_response(resp + p, 1);
            }
        } else if (command == SQLI_SQ_CLOSE) {
            ctx->closes++;
            open = false;
            p = build_done_response(resp, 0);
        } else if (command == SQLI_SQ_RELEASE) {
            p = build_done_response(resp, 0);
        } else if (command == SQLI_SQ_EXECUTE) {
            ctx->executes++;
            p = build_done_response(resp, 1);
            resp[p++] = 0;
            resp[p++] = SQLI_SQ_EOT;
        } else {
            ctx->bad_request = true;
            return NULL;
        }
        if (command == SQLI_SQ_CLOSE || command == SQLI_SQ_RELEASE) {
            resp[p++] = 0;
            resp[p++] = SQLI_SQ_EOT;
        }
        /* This fixture uses the short DONE format. */
        if (send(ctx->fd, resp, p, 0) != (ssize_t)p)
            return NULL;
        if (command == SQLI_SQ_RELEASE)
            return NULL;
    }
}

static void run_returning_routine_recovery(bool fail_open)
{
    int server_fd, client_fd;
    if (create_socket_pair(&server_fd, &client_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for routine regression");
    struct timeval timeout = {3, 0};
    setsockopt(server_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    routine_server_ctx ctx = {.fd = server_fd, .fail_open = fail_open};
    pthread_t thread;
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&thread, NULL, routine_server, &ctx));
    sqli_conn_t conn = {0};
    conn.state = SQLI_CONN_READY;
    conn.socket_fd = client_fd;
    conn.autocommit = true;
    sqli_stmt_t stmt = {0};
    stmt.conn = &conn;
    stmt.socket_fd = client_fd;
    stmt.stmt_id = 0x42;
    stmt.result.statement_type = 56; /* SQ_EXECPROC, not read-only SQL */
    stmt.result.column_count = 2;
    stmt.result.columns = calloc(2, sizeof(*stmt.result.columns));
    TEST_ASSERT_NOT_NULL(stmt.result.columns);
    for (int i = 0; i < 2; i++) {
        stmt.result.columns[i].type = SQLI_TYPE_INT;
        stmt.result.columns[i].encoded_length = 4;
    }
    sqli_status first = sqli_execute(&stmt);
    bool first_row = sqli_stmt_next(&stmt);
    int first_value = first_row ? test_read_int(sqli_stmt_result(&stmt), 0) : 0;
    /* Reexecute without exhausting the previous client result. */
    sqli_status failed = sqli_execute(&stmt);
    int sqlcode = conn.error_info.sqlcode;
    bool stale_row = sqli_stmt_next(&stmt);
    bool stale_result = sqli_stmt_result(&stmt) != NULL;
    sqli_status recovered = sqli_execute(&stmt);
    bool row = sqli_stmt_next(&stmt);
    int value = row ? test_read_int(sqli_stmt_result(&stmt), 1) : 0;
    bool has_error = conn.error_info.has_error;
    sqli_stmt_close(&stmt);
    pthread_join(thread, NULL);
    close(server_fd);
    close(client_fd);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, first);
    TEST_ASSERT_TRUE(first_row);
    TEST_ASSERT_EQUAL_INT(42, first_value);
    TEST_ASSERT_NOT_EQUAL(SQLI_OK, failed);
    TEST_ASSERT_EQUAL_INT(-746, sqlcode);
    TEST_ASSERT_FALSE(stale_row);
    TEST_ASSERT_FALSE(stale_result);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, recovered);
    TEST_ASSERT_TRUE(row);
    TEST_ASSERT_EQUAL_INT(43, value);
    TEST_ASSERT_FALSE(has_error);
    TEST_ASSERT_EQUAL_INT(3, ctx.opens);
    TEST_ASSERT_EQUAL_INT(3, ctx.closes);
    TEST_ASSERT_EQUAL_INT(0, ctx.executes);
    TEST_ASSERT_FALSE(ctx.bad_request);
}

void test_returning_routine_recovers_after_fetch_exception(void)
{
    run_returning_routine_recovery(false);
}

void test_returning_routine_recovers_after_open_exception(void)
{
    run_returning_routine_recovery(true);
}

void test_dml_describe_columns_do_not_open_cursor(void)
{
    int server_fd, client_fd;
    if (create_socket_pair(&server_fd, &client_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for DML regression");
    routine_server_ctx ctx = {.fd = server_fd};
    pthread_t thread;
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&thread, NULL, routine_server, &ctx));
    sqli_conn_t conn = {0};
    conn.socket_fd = client_fd;
    conn.state = SQLI_CONN_READY;
    conn.autocommit = false;
    sqli_stmt_t stmt = {0};
    stmt.conn = &conn;
    stmt.socket_fd = client_fd;
    stmt.stmt_id = 0x42;
    stmt.result.statement_type = 6; /* INSERT metadata can describe inputs */
    stmt.result.column_count = 1;
    stmt.result.columns = calloc(1, sizeof(*stmt.result.columns));
    TEST_ASSERT_NOT_NULL(stmt.result.columns);
    stmt.result.columns[0].type = SQLI_TYPE_INT;
    sqli_status rc = sqli_execute(&stmt);
    sqli_stmt_close(&stmt);
    pthread_join(thread, NULL);
    close(server_fd);
    close(client_fd);
    TEST_ASSERT_EQUAL_INT(SQLI_OK, rc);
    TEST_ASSERT_EQUAL_INT(1, ctx.executes);
    TEST_ASSERT_EQUAL_INT(1, ctx.begins);
    TEST_ASSERT_TRUE(conn.in_transaction);
    TEST_ASSERT_EQUAL_INT(0, ctx.opens);
    TEST_ASSERT_FALSE(ctx.bad_request);
}

static size_t build_extended_name_fixture(uint8_t *buf, uint16_t name_len,
                                          const uint8_t *names, size_t names_len)
{
    const uint8_t header[] = {
        0, SQLI_SQ_DESCRIBE, 0, 7, 0, 1, 0, 0, 0, 0,
        0, 4, 0, 1, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, SQLI_TYPE_INT,
        0, 0, 0, 0
    };
    memcpy(buf, header, sizeof(header));
    buf[16] = (uint8_t)(names_len >> 8);
    buf[17] = (uint8_t)names_len;
    size_t p = sizeof(header);
    for (int i = 0; i < 2; i++) {
        buf[p++] = (uint8_t)(name_len >> 8);
        buf[p++] = (uint8_t)name_len;
        memset(buf + p, 'x', name_len);
        p += name_len;
        if (name_len & 1)
            buf[p++] = 0;
    }
    const uint8_t tail[] = {0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 4};
    memcpy(buf + p, tail, sizeof(tail));
    p += sizeof(tail);
    memcpy(buf + p, names, names_len);
    p += names_len;
    if (names_len & 1)
        buf[p++] = 0;
    return p;
}

void test_dispatch_extended_names_and_padding(void)
{
    /* Long odd names must be drained fully; each missing pad must fail. */
    for (int scenario = 0; scenario < 5; scenario++) {
        int reader = -1, writer = -1;
        TEST_ASSERT_EQUAL_INT(0, create_socket_pair(&reader, &writer));
        uint8_t wire[1024];
        const uint8_t names[] = {'i', 'd', 0};
        size_t n = build_extended_name_fixture(wire, 257, names, sizeof(names));
        sqli_status expected = SQLI_IO_ERROR;
        if (scenario == 0) {
            n += build_done_response(wire + n, 0);
            expected = SQLI_OK;
        } else if (scenario == 1) {
            n = 32 + 2 + 257; /* missing owner padding */
        } else if (scenario == 2) {
            n = 32 + 260 + 2 + 257; /* missing type-name padding */
        } else if (scenario == 3) {
            n--; /* missing string-table padding */
        } else {
            wire[n - 2] = 'x'; /* no NUL within the three-byte names table */
            expected = SQLI_PROTO_ERROR;
        }
        TEST_ASSERT_EQUAL_INT((int)n, (int)write(writer, wire, n));
        TEST_ASSERT_EQUAL_INT(0, shutdown(writer, SHUT_WR));
        sqli_conn_t *conn = NULL;
        TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_create(&conn));
        conn->caps.extended_describe = true;
        sqli_result_t *result = calloc(1, sizeof(*result));
        TEST_ASSERT_NOT_NULL(result);
        sqli_status rc = sqli_receive_dispatch(reader, result, conn);
        if (scenario == 0) {
            TEST_ASSERT_EQUAL_STRING("id", result->columns[0].name);
            TEST_ASSERT_EQUAL_INT(SQLI_TYPE_INT, result->columns[0].type);
            TEST_ASSERT_EQUAL_UINT32(4, result->columns[0].encoded_length);
        }
        sqli_result_destroy(result);
        sqli_destroy(conn);
        close(reader);
        close(writer);
        TEST_ASSERT_EQUAL_INT(expected, rc);
    }
}

void test_conn_write_string_length_boundaries(void)
{
    sqli_conn_t *conn = NULL;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_create(&conn));
    char *value = malloc((size_t)UINT16_MAX + 2);
    TEST_ASSERT_NOT_NULL(value);
    const size_t lengths[] = {0, 4096, 4097, UINT16_MAX, (size_t)UINT16_MAX + 1};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        size_t n = lengths[i];
        memset(value, 'a', n);
        value[n] = '\0';
        conn->write_buf_len = 0;
        sqli_status rc = sqli_conn_write_str(conn, value);
        if (n > UINT16_MAX) {
            TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, rc);
            TEST_ASSERT_EQUAL_UINT32(0, conn->write_buf_len);
        } else {
            TEST_ASSERT_EQUAL_INT(SQLI_OK, rc);
            TEST_ASSERT_EQUAL_UINT32(n + 2, conn->write_buf_len);
            TEST_ASSERT_EQUAL_UINT8(n >> 8, conn->write_buf[0]);
            TEST_ASSERT_EQUAL_UINT8(n & 0xff, conn->write_buf[1]);
            if (n > 0)
                TEST_ASSERT_EQUAL_MEMORY(value, conn->write_buf + 2, n);
        }
    }
    free(value);
    sqli_destroy(conn);
}

void test_connect_rejects_oversized_credentials(void)
{
    sqli_conn_t *conn = NULL;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_create(&conn));
    char value[257];
    memset(value, 'x', sizeof(value) - 1);
    value[sizeof(value) - 1] = '\0';
    sqli_connect_params params = {0};
    params.hostname = "127.0.0.1";
    params.service = "1";
    params.username = "test";
    params.password = value;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_connect(conn, &params));
    TEST_ASSERT_NOT_NULL(strstr(sqli_error(conn), "password exceeds 255-byte limit"));
    TEST_ASSERT_EQUAL_INT(-1, conn->socket_fd);
    sqli_close(conn);
    params.password = "test";
    params.username = value;
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_STATE, sqli_connect(conn, &params));
    TEST_ASSERT_NOT_NULL(strstr(sqli_error(conn), "username exceeds 255-byte limit"));
    TEST_ASSERT_EQUAL_INT(-1, conn->socket_fd);
    sqli_destroy(conn);
}

static int dummy_stream_cb(const uint8_t *chunk, size_t len, void *ctx)
{
    (void)chunk;
    (void)len;
    if (ctx != NULL)
        (*(size_t *)ctx)++;
    return 0;
}

void test_tcp_send_sensitive_suppresses_byte_log(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable");

    const char *prev_env = getenv("SQLI_LOG_BYTES");
    char saved_env[16] = {0};
    bool had_env = (prev_env != NULL);
    if (had_env)
        snprintf(saved_env, sizeof(saved_env), "%s", prev_env);
    setenv("SQLI_LOG_BYTES", "1", 1);

    /* Capture stderr into a pipe while sending sensitive bytes */
    int err_pipe[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(err_pipe));
    fflush(stderr);
    int saved_stderr = dup(STDERR_FILENO);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, saved_stderr);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, dup2(err_pipe[1], STDERR_FILENO));

    const unsigned char secret[] = "SuperSecretPass!";
    ssize_t sent = sqli_tcp_send_sensitive(write_fd, secret, sizeof(secret) - 1);
    fflush(stderr);

    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, dup2(saved_stderr, STDERR_FILENO));
    close(saved_stderr);
    close(err_pipe[1]);

    if (had_env)
        setenv("SQLI_LOG_BYTES", saved_env, 1);
    else
        unsetenv("SQLI_LOG_BYTES");

    TEST_ASSERT_EQUAL_INT((int)(sizeof(secret) - 1), (int)sent);

    unsigned char recv_buf[32] = {0};
    ssize_t recvd = recv(read_fd, recv_buf, sizeof(recv_buf), 0);
    TEST_ASSERT_EQUAL_INT((int)(sizeof(secret) - 1), (int)recvd);
    TEST_ASSERT_EQUAL_MEMORY(secret, recv_buf, sizeof(secret) - 1);

    char err_buf[256] = {0};
    ssize_t err_n = read(err_pipe[0], err_buf, sizeof(err_buf) - 1);
    close(err_pipe[0]);
    TEST_ASSERT_EQUAL_INT(0, (int)err_n);

    close(read_fd);
    close(write_fd);
}

void test_receive_error_937_routine_diagnostic(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable");

    /* Build SQ_ERR(-937):
     *   opcode=13(2), sqlcode=-937(2), isamcode=0(2),
     *   offset(2), msg1(len=2,"ok"), sqlstate(5,"U0001") + pad(1),
     *   msg2(len=4,"boom"), SQ_EOT(2)
     */
    const uint8_t wire[] = {
        0x00, SQLI_SQ_ERR,
        0xFC, 0x57,             /* -937 */
        0x00, 0x00,             /* isam = 0 */
        0x00, 0x00,             /* offset (2 bytes, remove_64k_limit = 0) */
        0x00, 0x02, 'o', 'k',   /* first message */
        'U', '0', '0', '0', '1', 0x00, /* 5-byte SQLSTATE + 1-byte pad */
        0x00, 0x04, 'b', 'o', 'o', 'm', /* second message */
        0x00, SQLI_SQ_EOT
    };
    TEST_ASSERT_EQUAL_INT((int)sizeof(wire), (int)write(write_fd, wire, sizeof(wire)));

    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.state = SQLI_CONN_READY;
    conn.socket_fd = read_fd;

    sqli_result_t res;
    memset(&res, 0, sizeof(res));
    res.owner_conn = &conn;

    TEST_ASSERT_EQUAL_INT(SQLI_PROTO_ERROR, sqli_receive_dispatch(read_fd, &res, &conn));
    TEST_ASSERT_TRUE(res.saw_error);
    TEST_ASSERT_TRUE(res.saw_eot);
    TEST_ASSERT_EQUAL_INT(-937, conn.error_info.sqlcode);
    TEST_ASSERT_EQUAL_STRING("U0001", conn.error_info.sqlstate);
    TEST_ASSERT_NOT_NULL(strstr(conn.error_info.message, "boom"));

    sqli_result_cleanup(&res);
    close(read_fd);
    close(write_fd);
}

void test_sblob_open_rejects_invalid_locator_hex(void)
{
    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.state = SQLI_CONN_READY;
    conn.socket_fd = -1;

    int lofd = 42;
    /* SQL injection attempt */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT,
        sqli_sblob_open(&conn, "deadbeef'::BLOB, 4); DROP TABLE t; --", SQLI_LO_RDONLY, &lofd));
    TEST_ASSERT_EQUAL_INT(-1, lofd);

    /* Odd-length hex */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT,
        sqli_sblob_open(&conn, "abc", SQLI_LO_RDONLY, &lofd));

    /* Empty string */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT,
        sqli_sblob_open(&conn, "", SQLI_LO_RDONLY, &lofd));

    /* Non-hex character */
    TEST_ASSERT_EQUAL_INT(SQLI_INVALID_ARGUMENT,
        sqli_sblob_open(&conn, "00zz", SQLI_LO_RDONLY, &lofd));
}

void test_sblob_read_handles_negative_one_size(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable");

    /* Server replies to SQ_LODATA read with size = -1 (0xFFFFFFFF), followed by SQ_DONE + SQ_EOT. */
    uint8_t resp[64];
    size_t p = 0;
    resp[p++] = 0x00; resp[p++] = SQLI_SQ_LODATA;
    resp[p++] = 0x00; resp[p++] = 0x00; /* operation = 0 (LO_READ) */
    resp[p++] = 0xFF; resp[p++] = 0xFF; resp[p++] = 0xFF; resp[p++] = 0xFF; /* size = -1 */
    p += build_done_response(resp + p, 0);
    resp[p++] = 0x00; resp[p++] = SQLI_SQ_EOT;
    TEST_ASSERT_EQUAL_INT((int)p, (int)write(write_fd, resp, p));

    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.state = SQLI_CONN_READY;
    conn.socket_fd = read_fd;

    uint8_t out[16] = {0};
    size_t bytes_read = 99;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_sblob_read(&conn, 1, out, sizeof(out), &bytes_read));
    TEST_ASSERT_EQUAL_UINT(0, bytes_read);

    close(read_fd);
    close(write_fd);
}

void test_result_get_bytes_rejects_smart_lob_without_fetchblob(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable");
    set_nonblocking(write_fd);

    sqli_conn_t conn;
    memset(&conn, 0, sizeof(conn));
    conn.state = SQLI_CONN_READY;
    conn.socket_fd = read_fd;

    /* 5-byte opaque header: nullMarker=0, len=4, payload="loc!" */
    uint8_t tuple[] = {0x00, 0x00, 0x00, 0x00, 0x04, 'l', 'o', 'c', '!'};
    uint8_t *rows[] = {tuple};
    size_t lens[] = {sizeof(tuple)};

    const sqli_column_type types[2] = {SQLI_TYPE_BLOB, SQLI_TYPE_CLOB};
    for (size_t t = 0; t < 2; t++) {
        sqli_result_t result;
        memset(&result, 0, sizeof(result));
        result.owner_conn = &conn;
        result.stmt_id = 1;
        result.rows = rows;
        result.row_lens = lens;
        result.row_count = 1;
        result.column_count = 1;
        result.columns = calloc(1, sizeof(*result.columns));
        TEST_ASSERT_NOT_NULL(result.columns);
        result.columns[0].type = types[t];
        result.cursor = -1;
        result.current_row = -1;
        result.at_before_first = true;

        TEST_ASSERT_TRUE(sqli_result_next(&result));

        uint8_t buf[16];
        size_t req = 0;
        bool is_null = false;
        TEST_ASSERT_EQUAL_INT(SQLI_TYPE_MISMATCH,
            sqli_result_get_bytes(&result, 0, buf, sizeof(buf), &req, &is_null));

        size_t calls = 0;
        TEST_ASSERT_EQUAL_INT(SQLI_TYPE_MISMATCH,
            sqli_result_stream_bytes(&result, 0, 8, dummy_stream_cb, &calls));
        TEST_ASSERT_EQUAL_UINT(0, calls);

        /* Ensure zero bytes (no SQ_FETCHBLOB) were written to the socket. */
        uint8_t wire[32];
        ssize_t n = recv(write_fd, wire, sizeof(wire), MSG_DONTWAIT);
        TEST_ASSERT_TRUE(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));

        result.rows = NULL;
        result.row_lens = NULL;
        sqli_result_cleanup(&result);
    }

    close(read_fd);
    close(write_fd);
}

void test_collection_column_preserves_following_int_column(void)
{
    /* Col 0: SQLI_TYPE_SET with a null marker, a 4-byte length and text payload
     * Col 1: SQLI_TYPE_INT with value 0x0000002A (42) */
    uint8_t tuple[] = {
        0x00, 0x00, 0x00, 0x00, 0x06, 'S', 'E', 'T', '{', '1', '}',
        0x00, 0x00, 0x00, 0x2A
    };
    uint8_t *rows[] = {tuple};
    size_t lens[] = {sizeof(tuple)};

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.rows = rows;
    result.row_lens = lens;
    result.row_count = 1;
    result.column_count = 2;
    result.columns = calloc(2, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_SET;
    result.columns[1].type = SQLI_TYPE_INT;
    result.cursor = -1;
    result.current_row = -1;
    result.at_before_first = true;

    TEST_ASSERT_TRUE(sqli_result_next(&result));
    char collection[16];
    size_t required = 0;
    bool collection_null = true;
    TEST_ASSERT_EQUAL_INT(SQLI_OK,
        sqli_result_get_string_len(&result, 0, collection, sizeof(collection),
                                   &required, &collection_null));
    TEST_ASSERT_FALSE(collection_null);
    TEST_ASSERT_EQUAL_STRING("SET{1}", collection);
    int32_t col1_val = 0;
    bool col1_null = true;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_result_get_int(&result, 1, &col1_val, &col1_null));
    TEST_ASSERT_FALSE(col1_null);
    TEST_ASSERT_EQUAL_INT32(42, col1_val);

    result.rows = NULL;
    result.row_lens = NULL;
    sqli_result_cleanup(&result);
}

void test_sblob_write_uses_read_buf_and_drains_14b_done(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_conn_t *conn = NULL;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_create(&conn));
    conn->socket_fd = read_fd;
    conn->state = SQLI_CONN_READY;
    conn->caps.long_row_id = false;

    /* Pre-populate conn->read_buf with the first 2 bytes of SQ_LODATA (0x0061)
     * to verify sqli_sblob_write() reads through read_buf rather than raw fd. */
    conn->read_buf[0] = 0x00;
    conn->read_buf[1] = 0x61; /* SQ_LODATA = 97 */
    conn->read_buf_pos = 0;
    conn->read_buf_len = 2;

    /* Remaining response on wire:
     * optype=2(2B), resp_size=0(4B), SQ_DONE(2B) + 14B payload, SQ_EOT(2B), sentinel 0x5A */
    uint8_t wire[6 + 2 + 14 + 2 + 1];
    memset(wire, 0, sizeof(wire));
    wire[0] = 0x00; wire[1] = 0x02; /* optype = 2 */
    /* resp_size = 0 (indices 2..5) */
    wire[6] = 0x00; wire[7] = SQLI_SQ_DONE;
    /* 14 bytes of SQ_DONE payload (indices 8..21) */
    wire[22] = 0x00; wire[23] = SQLI_SQ_EOT;
    wire[24] = 0x5A; /* sentinel */
    TEST_ASSERT_EQUAL_INT((ssize_t)sizeof(wire), send(write_fd, wire, sizeof(wire), 0));

    const uint8_t payload[5] = {'h', 'e', 'l', 'l', 'o'};
    size_t written = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_sblob_write(conn, 1, payload, sizeof(payload), &written));
    TEST_ASSERT_EQUAL_UINT(sizeof(payload), written);

    /* Next byte read through buffered reader must be the sentinel 0x5A */
    uint8_t next_byte = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_conn_read_exact(conn, read_fd, &next_byte, 1));
    TEST_ASSERT_EQUAL_UINT8(0x5A, next_byte);

    conn->socket_fd = -1;
    sqli_destroy(conn);
    close(read_fd);
    close(write_fd);
}

void test_fetchblob_materialize_drains_14b_done_without_long_row_id(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_conn_t *conn = NULL;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_create(&conn));
    conn->socket_fd = read_fd;
    conn->state = SQLI_CONN_READY;
    conn->caps.long_row_id = false;

    /* 56-byte legacy BYTE descriptor (non-null, size=4) */
    uint8_t desc[56];
    memset(desc, 0, sizeof(desc));
    desc[11] = 4; /* size = 4 */
    uint8_t *rows[] = {desc};
    size_t lens[] = {sizeof(desc)};

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.owner_conn = conn;
    result.rows = rows;
    result.row_lens = lens;
    result.row_count = 1;
    result.column_count = 1;
    result.columns = calloc(1, sizeof(*result.columns));
    TEST_ASSERT_NOT_NULL(result.columns);
    result.columns[0].type = SQLI_TYPE_BYTE;
    result.cursor = -1;
    result.current_row = -1;
    result.at_before_first = true;
    TEST_ASSERT_TRUE(sqli_result_next(&result));

    /* Server reply: SQ_BLOB(2B) + chunk_len(2B=4) + "ABCD"
     * + SQ_DONE(2B) + 14B payload + SQ_EOT(2B) + sentinel 0x5A */
    uint8_t reply[2 + 2 + 4 + 2 + 14 + 2 + 1];
    memset(reply, 0, sizeof(reply));
    size_t p = 0;
    reply[p++] = 0; reply[p++] = SQLI_SQ_BLOB;
    reply[p++] = 0; reply[p++] = 4; /* chunk len */
    reply[p++] = 'A'; reply[p++] = 'B'; reply[p++] = 'C'; reply[p++] = 'D';
    reply[p++] = 0; reply[p++] = SQLI_SQ_DONE;
    p += 14; /* 14-byte SQ_DONE payload for !long_row_id */
    reply[p++] = 0; reply[p++] = SQLI_SQ_EOT;
    reply[p++] = 0x5A;
    TEST_ASSERT_EQUAL_INT((ssize_t)p, send(write_fd, reply, p, 0));

    uint8_t *blob = NULL;
    size_t blob_len = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_fetchblob_materialize(&result, 0, &blob, &blob_len));
    TEST_ASSERT_EQUAL_UINT(4, blob_len);
    TEST_ASSERT_EQUAL_MEMORY("ABCD", blob, 4);
    free(blob);

    uint8_t sentinel = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_conn_read_exact(conn, read_fd, &sentinel, 1));
    TEST_ASSERT_EQUAL_UINT8(0x5A, sentinel);

    result.rows = NULL;
    result.row_lens = NULL;
    sqli_result_cleanup(&result);
    conn->socket_fd = -1;
    sqli_destroy(conn);
    close(read_fd);
    close(write_fd);
}

void test_receive_lob_read_drains_excess_bytes_beyond_capacity(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_conn_t *conn = NULL;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_create(&conn));
    conn->socket_fd = read_fd;
    conn->state = SQLI_CONN_READY;

    /* SQ_LODATA(97), op=0, size=10, chunk=10("ABCDEFGHIJ"), SQ_EOT, sentinel 0x5A */
    uint8_t wire[] = {
        0x00, 97,
        0x00, 0x00,
        0x00, 0x00, 0x00, 10,
        0x00, 10,
        'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J',
        0x00, SQLI_SQ_EOT,
        0x5A
    };
    TEST_ASSERT_EQUAL_INT((ssize_t)sizeof(wire), send(write_fd, wire, sizeof(wire), 0));

    uint8_t out[4] = {0};
    size_t bytes_read = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_receive_lob_read(conn, out, sizeof(out), &bytes_read));
    TEST_ASSERT_EQUAL_UINT(4, bytes_read);
    TEST_ASSERT_EQUAL_MEMORY("ABCD", out, 4);

    uint8_t sentinel = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_conn_read_exact(conn, read_fd, &sentinel, 1));
    TEST_ASSERT_EQUAL_UINT8(0x5A, sentinel);

    conn->socket_fd = -1;
    sqli_destroy(conn);
    close(read_fd);
    close(write_fd);
}

void test_receive_error_one_byte_buffered_peeks_eot(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_conn_t *conn = NULL;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_create(&conn));
    conn->socket_fd = read_fd;
    conn->state = SQLI_CONN_READY;

    /* Put the entire SQ_ERR body + first byte (0x00) of SQ_EOT in read_buf,
     * and only the second byte (0x0C) of SQ_EOT + sentinel 0x5A on the socket. */
    uint8_t err_body[] = {
        0xFF, 0x38, /* sqlcode = -200 */
        0x00, 0x00, /* isam = 0 */
        0x00, 0x00, /* offset = 0 */
        0x00, 0x02, /* msg_len = 2 */
        'o', 'k',
        0x00        /* first byte of SQ_EOT */
    };
    memcpy(conn->read_buf, err_body, sizeof(err_body));
    conn->read_buf_pos = 0;
    conn->read_buf_len = sizeof(err_body);

    uint8_t tail[] = {SQLI_SQ_EOT, 0x5A};
    TEST_ASSERT_EQUAL_INT((ssize_t)sizeof(tail), send(write_fd, tail, sizeof(tail), 0));

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    TEST_ASSERT_EQUAL_INT(SQLI_PROTO_ERROR, sqli_receive_error(conn, read_fd, &result));
    TEST_ASSERT_TRUE(result.saw_eot);

    uint8_t sentinel = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_conn_read_exact(conn, read_fd, &sentinel, 1));
    TEST_ASSERT_EQUAL_UINT8(0x5A, sentinel);

    sqli_result_cleanup(&result);
    conn->socket_fd = -1;
    sqli_destroy(conn);
    close(read_fd);
    close(write_fd);
}

void test_dispatch_dbopen_echo_odd_length_drains_padding(void)
{
    int read_fd = -1, write_fd = -1;
    if (create_socket_pair(&read_fd, &write_fd) != 0)
        TEST_IGNORE_MESSAGE("socketpair unavailable for dispatch test");

    sqli_conn_t *conn = NULL;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_create(&conn));
    conn->socket_fd = read_fd;
    conn->state = SQLI_CONN_READY;

    /* SQ_DBOPEN(36), name_len=5("abcde"), 1 pad byte, 2 flags bytes, SQ_EOT, then SQ_EOT to finish dispatch */
    uint8_t wire[] = {
        0x00, SQLI_SQ_DBOPEN,
        0x00, 0x05,
        'a', 'b', 'c', 'd', 'e', 0x00,
        0x00, 0x00,
        0x00, SQLI_SQ_EOT,
        0x00, SQLI_SQ_EOT,
        0x5A
    };
    TEST_ASSERT_EQUAL_INT((ssize_t)sizeof(wire), send(write_fd, wire, sizeof(wire), 0));

    sqli_result_t result;
    memset(&result, 0, sizeof(result));
    result.require_eot = true;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_receive_dispatch(read_fd, &result, conn));

    uint8_t sentinel = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_conn_read_exact(conn, read_fd, &sentinel, 1));
    TEST_ASSERT_EQUAL_UINT8(0x5A, sentinel);

    sqli_result_cleanup(&result);
    conn->socket_fd = -1;
    sqli_destroy(conn);
    close(read_fd);
    close(write_fd);
}
