#define _POSIX_C_SOURCE 200809L
#include "unity.h"
#include "sqli_internal.h"
#include "sqli_descriptor_internal.h"
#include "sqli_tcp.h"
#include "sqli_protocol_internal.h"

#include <poll.h>
#include <pthread.h>
#include <time.h>
#include <errno.h>
#include <sys/socket.h>
#include <unistd.h>

enum { frame_capacity = 131072, tuple_length = 70000 };
static sqli_conn_t *connection;
static sqli_result_t result;
static int peer;
static int blocking_polls;
static bool count_polls;
static uint8_t frame[frame_capacity];
static size_t length;

int __real_poll(struct pollfd *fds, nfds_t count, int timeout);
int __wrap_poll(struct pollfd *fds, nfds_t count, int timeout)
{
    if (count_polls && timeout > 0)
        ++blocking_polls;
    return __real_poll(fds, count, timeout);
}

void setUp(void)
{
    int sockets[2];
    TEST_ASSERT_EQUAL_INT(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_create(&connection));
    connection->socket_fd = sockets[0];
    connection->state = SQLI_CONN_READY;
    connection->autocommit = true;
    connection->strict_protocol = true;
    peer = sockets[1];
    memset(&result, 0, sizeof(result));
    result.owner_conn = connection;
    length = 0;
    blocking_polls = 0;
    count_polls = false;
}
void tearDown(void)
{
    count_polls = false;
    sqli_result_cleanup(&result);
    if (connection != NULL) {
        TEST_ASSERT_EQUAL(SQLI_OK, sqli_conn_discard(connection));
        sqli_destroy(connection);
        connection = NULL;
    }
    TEST_ASSERT_EQUAL_INT(0, close(peer));
}
static void word(uint16_t value)
{
    TEST_ASSERT_TRUE(length + 2 <= sizeof(frame));
    frame[length++] = (uint8_t)(value >> 8);
    frame[length++] = (uint8_t)value;
}
static void dword(uint32_t value)
{
    word((uint16_t)(value >> 16));
    word((uint16_t)value);
}
static void done(void)
{
    word(SQLI_SQ_DONE); word(0); dword(1); dword(0); dword(0); word(SQLI_SQ_EOT);
}
static void send_frame(void)
{
    TEST_ASSERT_EQUAL_INT64((int64_t)length, write(peer, frame, length));
}
static void test_done_does_not_wait_for_optional_tail(void)
{
    sqli_stmt_t stmt = {0};
    stmt.conn = connection; stmt.socket_fd = connection->socket_fd;
    stmt.stmt_id = 1; stmt.result.statement_type = 4;
    for (int i = 0; i < 2; ++i) {
        length = 0; done(); send_frame();
        count_polls = true;
        sqli_status status = sqli_execute(&stmt);
        count_polls = false;
        TEST_ASSERT_EQUAL(SQLI_OK, status);
        TEST_ASSERT_EQUAL_INT(0, blocking_polls);
    }
    sqli_result_cleanup(&stmt.result);
}
static void test_tail_error_is_not_success(void)
{
    sqli_stmt_t stmt = {0};
    stmt.conn = connection; stmt.socket_fd = connection->socket_fd;
    stmt.stmt_id = 1; stmt.result.statement_type = 4;
    done(); word(UINT16_MAX); send_frame();
    TEST_ASSERT_EQUAL(SQLI_PROTO_ERROR, sqli_execute(&stmt));
    TEST_ASSERT_FALSE(stmt.result_valid);
    TEST_ASSERT_NOT_NULL(sqli_error(connection));
    sqli_result_cleanup(&stmt.result);
}
static void test_legacy_tuple_length(void)
{
    connection->caps.narrow_tuple = true;
    word(SQLI_SQ_TUPLE); word(0); word(4); dword(42); done(); send_frame();
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_receive_dispatch(connection->socket_fd, &result, connection));
    TEST_ASSERT_EQUAL_INT(1, result.row_count);
    TEST_ASSERT_EQUAL_UINT(4, result.row_lens[0]);
}
static void test_large_tuple_length(void)
{
    word(SQLI_SQ_TUPLE); word(0); dword(tuple_length);
    memset(frame + length, 0x5a, tuple_length); length += tuple_length;
    done(); send_frame();
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_receive_dispatch(connection->socket_fd, &result, connection));
    TEST_ASSERT_EQUAL_UINT(tuple_length, result.row_lens[0]);
    TEST_ASSERT_EQUAL_HEX8(0x5a, result.rows[0][tuple_length - 1]);
}
static void test_input_metadata_is_separate(void)
{
    connection->caps.named_parameters = true;
    word(SQLI_SQ_IDESCRIBE); word(1); word(0);
    word(SQLI_TYPE_INT); dword(0); word(0); word(0);
    word(0); word(4); dword(0); dword(4); done(); send_frame();
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_receive_dispatch(connection->socket_fd, &result, connection));
    TEST_ASSERT_NULL(result.descriptor);
    TEST_ASSERT_NOT_NULL(result.input_descriptor);
    size_t count = 0;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_descriptor_get_field_count(result.input_descriptor, &count));
    TEST_ASSERT_EQUAL_UINT(1, count);
    const sqli_descriptor_field_t *field = NULL;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_descriptor_get_field(result.input_descriptor, 0, &field));
    sqli_column_type type;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_descriptor_field_get_type(field, &type));
    TEST_ASSERT_EQUAL(SQLI_TYPE_INT, type);
}
static void test_generated_tuple_requires_descriptor(void)
{
    word(SQLI_SQ_SGKTUPLE); send_frame();
    TEST_ASSERT_EQUAL(SQLI_PROTO_ERROR, sqli_receive_dispatch(connection->socket_fd, &result, connection));
}
static void test_legacy_fetch_layout(void)
{
    connection->caps.narrow_fetch = true;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_send_fetch(connection->socket_fd, 1, &result));
    const uint8_t expected[] = {0, SQLI_SQ_ID, 0, 1, 0, SQLI_SQ_NFETCH, 0x7f, 0xff, 0, SQLI_SQ_EOT};
    uint8_t received[sizeof(expected)];
    TEST_ASSERT_EQUAL_INT64(sizeof(received), read(peer, received, sizeof(received)));
    TEST_ASSERT_EQUAL_MEMORY(expected, received, sizeof(expected));
}
static void *send_fragmented_eot(void *argument)
{
    int *status = argument;
    const uint8_t bytes[] = {0, SQLI_SQ_EOT};
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        struct timespec delay = {.tv_nsec = 10000000};
        if (nanosleep(&delay, NULL) != 0 || write(peer, bytes + i, 1) != 1) {
            *status = -1;
            return NULL;
        }
    }
    *status = 0;
    return NULL;
}
static void test_execute_consumes_fragmented_eot(void)
{
    sqli_stmt_t stmt = {0};
    stmt.conn = connection; stmt.socket_fd = connection->socket_fd;
    stmt.stmt_id = 1; stmt.result.statement_type = 4;
    done(); length -= 2; send_frame();
    pthread_t sender;
    int sender_status = -1;
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&sender, NULL, send_fragmented_eot, &sender_status));
    sqli_status status = sqli_execute(&stmt);
    TEST_ASSERT_EQUAL_INT(0, pthread_join(sender, NULL));
    TEST_ASSERT_EQUAL_INT(0, sender_status);
    TEST_ASSERT_EQUAL(SQLI_OK, status);
    TEST_ASSERT_TRUE(stmt.result.saw_eot);
    uint8_t byte;
    TEST_ASSERT_EQUAL_INT(-1, recv(connection->socket_fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT));
    TEST_ASSERT_TRUE(errno == EAGAIN || errno == EWOULDBLOCK);
    sqli_result_cleanup(&stmt.result);
}
/* Respond only after each request, so no future reply can be drained early. */
struct lifecycle_server {
    bool fragmented;
    int status;
};
static void *serve_statement_lifecycle(void *argument)
{
    struct lifecycle_server *server = argument;
    const uint8_t describe[] = {0, SQLI_SQ_DESCRIBE, 0, 4, 0, 1,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const uint8_t completion[] = {0, SQLI_SQ_DONE, 0, 0,
        0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0};
    const uint8_t eot[] = {0, SQLI_SQ_EOT};
    server->status = -1;
    for (int request = 0; request < 8; ++request) {
        uint8_t previous = 255, byte;
        do {
            if (read(peer, &byte, 1) != 1) return NULL;
            if (previous == 0 && byte == SQLI_SQ_EOT) break;
            previous = byte;
        } while (true);
        uint8_t response[sizeof(describe) + sizeof(completion) + sizeof(eot)];
        size_t size = 0;
        if (request % 4 == 0) {
            memcpy(response, describe, sizeof(describe));
            size += sizeof(describe);
        }
        if (request % 4 < 2) {
            memcpy(response + size, completion, sizeof(completion));
            size += sizeof(completion);
        }
        if (!server->fragmented) {
            memcpy(response + size, eot, sizeof(eot));
            size += sizeof(eot);
        }
        if (size != 0 && write(peer, response, size) != (ssize_t)size) return NULL;
        if (server->fragmented) {
            int status = -1;
            send_fragmented_eot(&status);
            if (status != 0) return NULL;
        }
    }
    server->status = 0;
    return NULL;
}
static void check_statement_lifecycle(bool fragmented)
{
    struct lifecycle_server server = {.fragmented = fragmented, .status = -1};
    pthread_t sender;
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&sender, NULL, serve_statement_lifecycle, &server));
    sqli_status status = SQLI_OK;
    count_polls = !fragmented;
    for (int iteration = 0; iteration < 2 && status == SQLI_OK; ++iteration) {
        sqli_stmt_t *stmt = NULL;
        status = sqli_prepare(connection, "UPDATE t SET v = 1", NULL, &stmt);
        if (status == SQLI_OK) status = sqli_execute(stmt);
        sqli_stmt_destroy(stmt);
    }
    count_polls = false;
    /* Unblock the peer if a client operation failed before sending all requests. */
    TEST_ASSERT_EQUAL_INT(0, shutdown(connection->socket_fd, SHUT_WR));
    TEST_ASSERT_EQUAL_INT(0, pthread_join(sender, NULL));
    TEST_ASSERT_EQUAL(SQLI_OK, status);
    TEST_ASSERT_EQUAL_INT(0, server.status);
    TEST_ASSERT_EQUAL_INT(0, blocking_polls);
    TEST_ASSERT_FALSE(sqli_protocol_has_buffered_data(connection, connection->socket_fd));
    uint8_t byte;
    TEST_ASSERT_EQUAL_INT(-1, recv(connection->socket_fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT));
    TEST_ASSERT_TRUE(errno == EAGAIN || errno == EWOULDBLOCK);
}
static void test_statement_lifecycle_has_no_optional_waits(void)
{
    check_statement_lifecycle(false);
}
static void test_statement_lifecycle_consumes_fragmented_eot(void)
{
    check_statement_lifecycle(true);
}
static void test_input_metadata_truncation(void)
{
    word(SQLI_SQ_IDESCRIBE); word(1); word(SQLI_TYPE_INT); dword(0); word(0);
    send_frame();
    TEST_ASSERT_EQUAL_INT(0, shutdown(peer, SHUT_WR));
    TEST_ASSERT_EQUAL(SQLI_IO_ERROR, sqli_receive_dispatch(connection->socket_fd, &result, connection));
    TEST_ASSERT_NULL(result.input_descriptor);
}
static void test_zero_input_parameters(void)
{
    word(SQLI_SQ_IDESCRIBE); word(0); done(); send_frame();
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_receive_dispatch(connection->socket_fd, &result, connection));
    size_t count = 1;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_descriptor_get_field_count(result.input_descriptor, &count));
    TEST_ASSERT_EQUAL_UINT(0, count);
}
static void test_large_describe_tuple_size(void)
{
    connection->caps.large_tuple_mode = true;
    connection->caps.extended_describe = true;
    word(SQLI_SQ_DESCRIBE); word(2); word(1); dword(0);
    dword(tuple_length); word(0); dword(0); done(); send_frame();
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_receive_dispatch(connection->socket_fd, &result, connection));
    TEST_ASSERT_NOT_NULL(result.descriptor);
    TEST_ASSERT_EQUAL_UINT(tuple_length, result.descriptor->info.tuple_size);
}

static void test_puterror_preserves_partial_count(void)
{
    connection->caps.remove_64k_limit = true;
    result.require_eot = true;
    word(SQLI_SQ_PUTERROR); dword(1);
    word((uint16_t)-239); word((uint16_t)-100); dword(40); word(0);
    word(SQLI_SQ_EOT); send_frame();
    TEST_ASSERT_EQUAL(SQLI_PROTO_ERROR, sqli_receive_dispatch(connection->socket_fd, &result, connection));
    TEST_ASSERT_TRUE(result.saw_insert_error);
    TEST_ASSERT_TRUE(result.saw_eot);
    TEST_ASSERT_EQUAL_INT64(1, result.rows_affected);
    TEST_ASSERT_EQUAL_INT(-239, connection->error_info.sqlcode);
    TEST_ASSERT_EQUAL_INT(-100, connection->error_info.isamcode);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_statement_lifecycle_has_no_optional_waits);
    RUN_TEST(test_statement_lifecycle_consumes_fragmented_eot);
    RUN_TEST(test_done_does_not_wait_for_optional_tail);
    RUN_TEST(test_tail_error_is_not_success);
    RUN_TEST(test_legacy_tuple_length);
    RUN_TEST(test_large_tuple_length);
    RUN_TEST(test_input_metadata_is_separate);
    RUN_TEST(test_generated_tuple_requires_descriptor);
    RUN_TEST(test_legacy_fetch_layout);
    RUN_TEST(test_execute_consumes_fragmented_eot);
    RUN_TEST(test_input_metadata_truncation);
    RUN_TEST(test_zero_input_parameters);
    RUN_TEST(test_large_describe_tuple_size);
    RUN_TEST(test_puterror_preserves_partial_count);
    return UNITY_END();
}
