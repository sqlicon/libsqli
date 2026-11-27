#define _POSIX_C_SOURCE 200809L
#include "sqli_sblob_internal.h"
#include "libsqli/sqli_sblob.h"
#include "libsqli/sqli.h"
#include "unity.h"
#include "sqli_internal.h"

#include <string.h>
#include <pthread.h>
#include <time.h>
#include <errno.h>
#include <sys/socket.h>
#include <unistd.h>

enum { reader_chunk = 7, failure_after = 37, complete_length = 257,
       ack_size = 10, response_capacity = 512 };
static sqli_conn_t *connection;
static int sockets[2];
static sqli_sblob_t lob;
struct reader_state { size_t supplied, limit; bool fail, overflow; };

void setUp(void)
{
    sockets[0] = sockets[1] = -1;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_create(&connection));
    TEST_ASSERT_EQUAL_INT(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
    connection->socket_fd = sockets[0];
    connection->state = SQLI_CONN_READY;
    lob = (sqli_sblob_t){.lofd = 42, .open = true, .type = SQLI_SBLOB_BLOB};
}
void tearDown(void)
{
    if (connection != NULL) {
        connection->socket_fd = -1;
        sqli_destroy(connection);
        connection = NULL;
    }
    for (size_t i = 0; i < 2; i++) {
        if (sockets[i] >= 0)
            close(sockets[i]);
        sockets[i] = -1;
    }
}
static sqli_status reader(void *context, unsigned char *buffer, size_t capacity, size_t *count)
{
    struct reader_state *state = context;
    if (state->supplied == state->limit) {
        if (state->overflow) {
            *count = capacity + 1;
            return SQLI_OK;
        }
        *count = state->fail ? 1 : 0; /* Bytes from a failing callback do not count. */
        return state->fail ? SQLI_ERR : SQLI_OK;
    }
    size_t length = state->limit - state->supplied;
    if (length > reader_chunk)
        length = reader_chunk;
    if (length > capacity)
        return SQLI_BUFFER_TOO_SMALL;
    for (size_t i = 0; i < length; i++)
        buffer[i] = (unsigned char)((state->supplied + i) & 0xff);
    state->supplied += length;
    *count = length;
    return SQLI_OK;
}
static void responses(size_t count, bool malformed_tail)
{
    uint8_t bytes[response_capacity];
    const uint8_t ack[ack_size] = {0, SQLI_SQ_LODATA, 0, 2, 0, 0, 0, 0, 0, SQLI_SQ_EOT};
    TEST_ASSERT_TRUE(count <= (sizeof(bytes) - 2) / sizeof(ack));
    size_t length = 0;
    for (size_t i = 0; i < count; i++) {
        memcpy(bytes + length, ack, sizeof(ack));
        length += sizeof(ack);
    }
    if (malformed_tail) {
        bytes[length++] = 0xff;
        bytes[length++] = 0xff;
    }
    if (length != 0) {
        ssize_t sent = write(sockets[1], bytes, length);
        TEST_ASSERT_TRUE(sent >= 0);
        TEST_ASSERT_EQUAL_UINT(length, (size_t)sent);
    }
}
static void test_reader_failure_retains_37_confirmed_bytes(void)
{
    responses((failure_after + reader_chunk - 1) / reader_chunk, false);
    struct reader_state state = {.limit = failure_after, .fail = true};
    uint64_t written = UINT64_MAX;
    TEST_ASSERT_EQUAL_INT(SQLI_ERR, sqli_sblob_write_stream(connection, &lob, reader, &state, &written));
    TEST_ASSERT_EQUAL_UINT64(failure_after, written);
    TEST_ASSERT_TRUE(lob.open);
    TEST_ASSERT_EQUAL_INT(SQLI_CONN_READY, connection->state);
    TEST_ASSERT_EQUAL_STRING("smart large object stream reader callback failed", sqli_error(connection));
}
static void test_protocol_failure_keeps_only_prior_acknowledgments(void)
{
    responses(1, true);
    struct reader_state state = {.limit = complete_length};
    uint64_t written = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_PROTO_ERROR, sqli_sblob_write_stream(connection, &lob, reader, &state, &written));
    TEST_ASSERT_EQUAL_UINT64(reader_chunk, written);
    TEST_ASSERT_EQUAL_UINT(reader_chunk * 2, state.supplied);
    TEST_ASSERT_NOT_NULL(strstr(sqli_error(connection), "unexpected opcode"));
}
static void test_lost_ack_keeps_prior_progress(void)
{
    responses(1, false);
    TEST_ASSERT_EQUAL_INT(0, shutdown(sockets[1], SHUT_WR));
    struct reader_state state = {.limit = complete_length};
    uint64_t written = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_IO_ERROR, sqli_sblob_write_stream(connection, &lob, reader, &state, &written));
    TEST_ASSERT_EQUAL_UINT64(reader_chunk, written);
}
static void test_reader_overflow_preserves_prior_progress(void)
{
    responses(1, false);
    struct reader_state state = {.limit = reader_chunk, .overflow = true};
    uint64_t written = 0;
    TEST_ASSERT_EQUAL_INT(SQLI_ERR, sqli_sblob_write_stream(connection, &lob, reader, &state, &written));
    TEST_ASSERT_EQUAL_UINT64(reader_chunk, written);
}
static void test_eof_initial_failure_and_success(void)
{
    struct reader_state state = {0};
    uint64_t written = UINT64_MAX;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_sblob_write_stream(connection, &lob, reader, &state, &written));
    TEST_ASSERT_EQUAL_UINT64(0, written);
    state.fail = true;
    written = UINT64_MAX;
    TEST_ASSERT_EQUAL_INT(SQLI_ERR, sqli_sblob_write_stream(connection, &lob, reader, &state, &written));
    TEST_ASSERT_EQUAL_UINT64(0, written);
    responses((complete_length + reader_chunk - 1) / reader_chunk, false);
    state = (struct reader_state){.limit = complete_length};
    lob.type = SQLI_SBLOB_CLOB;
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_sblob_write_stream(connection, &lob, reader, &state, &written));
    TEST_ASSERT_EQUAL_UINT64(complete_length, written);
    state = (struct reader_state){0};
    TEST_ASSERT_EQUAL_INT(SQLI_OK, sqli_sblob_write_stream(connection, &lob, reader, &state, NULL));
}
static void test_read_requires_complete_trailer(void)
{
    const uint8_t response[] = {0, SQLI_SQ_LODATA, 0, 0, 0, 0, 0, 2,
                               0, 2, 'a', 'b'};
    TEST_ASSERT_EQUAL_INT(sizeof(response), write(sockets[1], response, sizeof(response)));
    TEST_ASSERT_EQUAL_INT(0, shutdown(sockets[1], SHUT_WR));
    char buffer[2];
    size_t count = 42;
    TEST_ASSERT_EQUAL_INT(SQLI_IO_ERROR,
                         sqli_sblob_read(connection, lob.lofd, buffer, sizeof(buffer), &count));
    TEST_ASSERT_EQUAL_UINT(0, count);
}

static void test_seek_minimum_offset_encoding_and_trailer(void)
{
    const uint8_t response[] = {0, SQLI_SQ_LODATA, 0, 0, 0, 0, 0, 0};
    TEST_ASSERT_EQUAL_INT(sizeof(response), write(sockets[1], response, sizeof(response)));
    TEST_ASSERT_EQUAL_INT(0, shutdown(sockets[1], SHUT_WR));
    char buffer[2];
    size_t count = 42;
    TEST_ASSERT_EQUAL_INT(SQLI_IO_ERROR,
        sqli_sblob_read_seek(connection, lob.lofd, INT64_MIN, buffer, sizeof(buffer), &count));
    TEST_ASSERT_EQUAL_UINT(0, count);
    uint8_t request[26];
    TEST_ASSERT_EQUAL_INT(sizeof(request), read(sockets[1], request, sizeof(request)));
    const uint8_t minimum_offset[] = {0xff, 0xff, 0, 0, 0, 0, 0x80, 0, 0, 0};
    TEST_ASSERT_EQUAL_MEMORY(minimum_offset, request + 12, sizeof(minimum_offset));
    TEST_ASSERT_EQUAL_UINT8(1, request[23]); /* Relative seek. */
}

enum { create_response_capacity = 1024, long_name_length = 257, locator_length = 72,
       create_request_capacity = 4096, fragment_delay_ns = 1000000 };
struct create_response {
    uint8_t bytes[create_response_capacity];
    size_t length;
    int status;
};
static void append_word(struct create_response *response, uint16_t value)
{
    TEST_ASSERT_TRUE(response->length <= sizeof(response->bytes) - 2);
    response->bytes[response->length++] = (uint8_t)(value >> 8);
    response->bytes[response->length++] = (uint8_t)value;
}
static void append_name(struct create_response *response, size_t length)
{
    TEST_ASSERT_TRUE(length <= UINT16_MAX);
    append_word(response, (uint16_t)length);
    TEST_ASSERT_TRUE(length <= sizeof(response->bytes) - response->length);
    memset(response->bytes + response->length, 'x', length);
    response->length += length;
}
static void *send_create_response(void *argument)
{
    struct create_response *response = argument;
    response->status = -1;
    /* This fixed create request has no embedded EOT sequence in its payload. */
    uint8_t previous = 255, byte = 0;
    for (size_t i = 0; i < create_request_capacity; ++i) {
        if (read(sockets[1], &byte, 1) != 1) goto cleanup;
        if (previous == 0 && byte == SQLI_SQ_EOT) break;
        previous = byte;
        if (i + 1 == create_request_capacity) goto cleanup;
    }
    /* Fragment the response independently of the parser's requested lengths. */
    for (size_t sent = 0; sent < response->length;) {
        size_t count = response->length - sent;
        if (count > reader_chunk) count = reader_chunk;
        ssize_t written = write(sockets[1], response->bytes + sent, count);
        if (written <= 0) goto cleanup;
        sent += (size_t)written;
        struct timespec delay = {.tv_nsec = fragment_delay_ns};
        if (nanosleep(&delay, NULL) != 0) goto cleanup;
    }
    response->status = 0;
cleanup:
    if (shutdown(sockets[1], SHUT_WR) != 0) response->status = -1;
    return NULL;
}
static void check_create_name_padding(size_t owner_length, size_t type_length, int missing_pad)
{
    struct create_response response = {0};
    append_word(&response, 103); /* SQ_FPROUTINE */
    append_word(&response, 2); /* locator and descriptor */
    append_word(&response, 44); /* opaque locator */
    append_name(&response, owner_length);
    if (missing_pad != 1) {
        if (owner_length & 1u) response.bytes[response.length++] = 0;
        append_name(&response, type_length);
        if (missing_pad != 2) {
            if (type_length & 1u) response.bytes[response.length++] = 0;
            append_word(&response, 0); append_word(&response, 0); /* indicator, precision */
            append_word(&response, 0); append_word(&response, locator_length);
            memset(response.bytes + response.length, 0x5a, locator_length);
            response.length += locator_length;
            append_word(&response, SQLI_TYPE_INT);
            append_word(&response, 0); append_word(&response, 0);
            append_word(&response, 0); append_word(&response, 42);
            append_word(&response, SQLI_SQ_EOT);
        }
    }
    connection->lo_create_fphandle = 1; /* Bypass unrelated routine lookup. */
    pthread_t sender;
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&sender, NULL, send_create_response, &response));
    sqli_sblob_t *created = NULL;
    sqli_status status = sqli_sblob_create(connection, SQLI_SBLOB_BLOB, NULL, &created);
    TEST_ASSERT_EQUAL_INT(0, pthread_join(sender, NULL));
    TEST_ASSERT_EQUAL_INT(0, response.status);
    if (missing_pad != 0) {
        TEST_ASSERT_EQUAL_INT(SQLI_IO_ERROR, status);
        TEST_ASSERT_NULL(created);
    } else {
        TEST_ASSERT_EQUAL_INT(SQLI_OK, status);
        TEST_ASSERT_NOT_NULL(created);
        TEST_ASSERT_TRUE(created->open);
        TEST_ASSERT_EQUAL_INT(42, created->lofd);
        TEST_ASSERT_EQUAL_UINT(locator_length, created->locator_len);
        for (size_t i = 0; i < created->locator_len; ++i)
            TEST_ASSERT_EQUAL_HEX8(0x5a, created->locator[i]);
        sqli_sblob_destroy(created);
        uint8_t byte;
        TEST_ASSERT_EQUAL_INT(0, recv(sockets[0], &byte, 1, MSG_DONTWAIT));
    }
}
static void test_create_odd_names_and_chunked_drain(void)
{
    check_create_name_padding(long_name_length, long_name_length, 0);
}
static void test_create_even_names(void)
{
    check_create_name_padding(8, 4, 0);
}
static void test_create_missing_owner_padding(void)
{
    check_create_name_padding(long_name_length, 4, 1);
}
static void test_create_missing_type_padding(void)
{
    check_create_name_padding(8, long_name_length, 2);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_create_odd_names_and_chunked_drain);
    RUN_TEST(test_create_even_names);
    RUN_TEST(test_create_missing_owner_padding);
    RUN_TEST(test_create_missing_type_padding);
    RUN_TEST(test_read_requires_complete_trailer);
    RUN_TEST(test_seek_minimum_offset_encoding_and_trailer);
    RUN_TEST(test_reader_failure_retains_37_confirmed_bytes);
    RUN_TEST(test_protocol_failure_keeps_only_prior_acknowledgments);
    RUN_TEST(test_lost_ack_keeps_prior_progress);
    RUN_TEST(test_reader_overflow_preserves_prior_progress);
    RUN_TEST(test_eof_initial_failure_and_success);
    return UNITY_END();
}
