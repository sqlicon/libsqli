#define _POSIX_C_SOURCE 200809L
#include "libsqli/sqli.h"
#include "unity.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { sql_capacity = 16384, wide_columns = 200, column_width = 128 };
static sqli_conn_t *connection;
static sqli_stmt_t *statement;
static sqli_descriptor_t *descriptor;
static sqli_result_t *result;
static sqli_insert_cursor_t *insert_cursor;

void setUp(void)
{
    sqli_connect_params params = {
        .hostname = getenv("SQLI_TEST_HOST"), .service = getenv("SQLI_TEST_PORT"),
        .server = getenv("SQLI_TEST_SERVER"), .username = getenv("SQLI_TEST_USER"),
        .password = getenv("SQLI_TEST_PASS"), .database = getenv("SQLI_TEST_DB"),
        .client_locale = getenv("SQLI_TEST_CLIENT_LOCALE"),
        .db_locale = getenv("SQLI_TEST_DB_LOCALE")
    };
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_create(&connection));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_connect(connection, &params));
}
void tearDown(void)
{
    sqli_insert_cursor_destroy(insert_cursor); insert_cursor = NULL;
    sqli_descriptor_release(descriptor); descriptor = NULL;
    sqli_result_destroy(result); result = NULL;
    sqli_stmt_destroy(statement); statement = NULL;
    sqli_destroy(connection); connection = NULL;
}
static void execute_sql(const char *sql)
{
    TEST_ASSERT_EQUAL_MESSAGE(SQLI_OK, sqli_query(connection, sql, &result), sql);
    sqli_result_destroy(result); result = NULL;
}
static void test_generated_keys_and_input_metadata(void)
{
    const char *types[] = {"SERIAL", "SERIAL8", "BIGSERIAL"};
    for (size_t type = 0; type < sizeof(types) / sizeof(types[0]); ++type) {
        char sql[sql_capacity];
        int size = snprintf(sql, sizeof(sql),
            "CREATE TEMP TABLE sqli_review_keys (id %s, value INTEGER)", types[type]);
        TEST_ASSERT_TRUE(size > 0 && (size_t)size < sizeof(sql));
        execute_sql(sql);
        TEST_ASSERT_EQUAL(SQLI_OK, sqli_prepare_generated_keys(connection,
            "INSERT INTO sqli_review_keys VALUES (0, ?)", NULL, &statement));
        TEST_ASSERT_EQUAL(SQLI_OK, sqli_stmt_describe_parameters(statement, &descriptor));
        size_t count = 0;
        TEST_ASSERT_EQUAL(SQLI_OK, sqli_descriptor_get_field_count(descriptor, &count));
        TEST_ASSERT_EQUAL_UINT(1, count);
        const sqli_descriptor_field_t *field = NULL;
        sqli_column_type parameter_type;
        TEST_ASSERT_EQUAL(SQLI_OK, sqli_descriptor_get_field(descriptor, 0, &field));
        TEST_ASSERT_EQUAL(SQLI_OK, sqli_descriptor_field_get_type(field, &parameter_type));
        TEST_ASSERT_EQUAL(SQLI_TYPE_INT, parameter_type);
        for (int value = 1; value <= 2; ++value) {
            TEST_ASSERT_EQUAL(SQLI_OK, sqli_bind_int(statement, 0, value));
            TEST_ASSERT_EQUAL(SQLI_OK, sqli_execute(statement));
            sqli_result_t *keys = sqli_stmt_generated_keys(statement);
            TEST_ASSERT_NOT_NULL(keys);
            TEST_ASSERT_EQUAL(SQLI_OK, sqli_result_fetch(keys));
            int64_t key = 0;
            bool is_null = true;
            TEST_ASSERT_EQUAL(SQLI_OK, sqli_result_get_int64(keys, 0, &key, &is_null));
            TEST_ASSERT_FALSE(is_null);
            TEST_ASSERT_EQUAL_INT64(value, key);
            TEST_ASSERT_EQUAL(SQLI_EOF, sqli_result_fetch(keys));
        }
        sqli_stmt_destroy(statement); statement = NULL;
        /* The owned input snapshot remains usable after destroying the statement. */
        TEST_ASSERT_EQUAL(SQLI_OK, sqli_descriptor_get_field_count(descriptor, &count));
        TEST_ASSERT_EQUAL_UINT(1, count);
        sqli_descriptor_release(descriptor); descriptor = NULL;
        execute_sql("DROP TABLE sqli_review_keys");
    }
}
static void test_wide_rows_across_fetches(void)
{
    char sql[sql_capacity];
    size_t used = 0;
    for (int column = 0; column < wide_columns; ++column) {
        int size = snprintf(sql + used, sizeof(sql) - used,
            "%sCAST('x' AS CHAR(%d)) AS c%d", column == 0 ? "SELECT " : ", ",
            column_width, column);
        TEST_ASSERT_TRUE(size > 0 && (size_t)size < sizeof(sql) - used);
        used += (size_t)size;
    }
    int size = snprintf(sql + used, sizeof(sql) - used,
        " FROM systables WHERE tabid BETWEEN 1 AND 4");
    TEST_ASSERT_TRUE(size > 0 && (size_t)size < sizeof(sql) - used);
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_query(connection, sql, &result));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_result_get_descriptor(result, &descriptor));
    size_t columns = 0;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_descriptor_get_field_count(descriptor, &columns));
    TEST_ASSERT_EQUAL_UINT(wide_columns, columns);
    int rows = 0;
    sqli_status status;
    while ((status = sqli_result_fetch(result)) == SQLI_OK) {
        for (size_t column = 0; column < columns; ++column) {
            const char *value = sqli_result_get_string(result, column);
            TEST_ASSERT_NOT_NULL(value);
            TEST_ASSERT_EQUAL_CHAR('x', value[0]);
        }
        ++rows;
    }
    TEST_ASSERT_EQUAL(SQLI_EOF, status);
    TEST_ASSERT_EQUAL_INT(4, rows);
}
static void put_insert_row(int id, const char *name)
{
    sqli_stmt_t *bindings = sqli_insert_cursor_statement(insert_cursor);
    TEST_ASSERT_NOT_NULL(bindings);
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_bind_int(bindings, 0, id));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_bind_string(bindings, 1, name));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_insert_cursor_put(insert_cursor));
}
static void test_insert_cursor_partial_failure(void)
{
    execute_sql("CREATE TEMP TABLE sqli_review_put (id INTEGER PRIMARY KEY, name CHAR(32)) WITH NO LOG");
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_insert_cursor_open(connection,
        "INSERT INTO sqli_review_put VALUES (?, ?)", 108, &insert_cursor));
    put_insert_row(1, "row_1"); put_insert_row(2, "row_2"); put_insert_row(3, "row_3");
    TEST_ASSERT_EQUAL(SQLI_LIMIT_EXCEEDED, sqli_insert_cursor_put(insert_cursor));
    sqli_insert_flush_result flushed;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_insert_cursor_flush(insert_cursor, &flushed));
    TEST_ASSERT_EQUAL_UINT(3, flushed.submitted);
    TEST_ASSERT_TRUE(flushed.rows_known);
    TEST_ASSERT_EQUAL_INT64(3, flushed.rows_inserted);
    put_insert_row(4, "row_4"); put_insert_row(2, "duplicate"); put_insert_row(5, "row_5");
    TEST_ASSERT_EQUAL(SQLI_PROTO_ERROR, sqli_insert_cursor_flush(insert_cursor, &flushed));
    TEST_ASSERT_EQUAL_UINT(3, flushed.submitted);
    TEST_ASSERT_TRUE(flushed.rows_known);
    TEST_ASSERT_EQUAL_INT64(1, flushed.rows_inserted);
    TEST_ASSERT_EQUAL(SQLI_INVALID_STATE, sqli_insert_cursor_put(insert_cursor));
    sqli_insert_cursor_destroy(insert_cursor); insert_cursor = NULL;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_query(connection, "SELECT COUNT(*) FROM sqli_review_put", &result));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_result_fetch(result));
    int64_t count = 0; bool is_null = true;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_result_get_int64(result, 0, &count, &is_null));
    TEST_ASSERT_FALSE(is_null);
    TEST_ASSERT_EQUAL_INT64(4, count);
}

static void test_insert_cursor_bounds_nulls_and_discard(void)
{
    execute_sql("CREATE TEMP TABLE sqli_review_small (id SMALLINT, name CHAR(3)) WITH NO LOG");
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_insert_cursor_open(connection,
        "INSERT INTO sqli_review_small VALUES (?, ?)", 64, &insert_cursor));
    sqli_insert_flush_result flushed;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_insert_cursor_flush(insert_cursor, &flushed));
    TEST_ASSERT_EQUAL_UINT(0, flushed.submitted);
    sqli_stmt_t *bindings = sqli_insert_cursor_statement(insert_cursor);
    TEST_ASSERT_NOT_NULL(bindings);
    TEST_ASSERT_EQUAL(SQLI_INVALID_STATE, sqli_execute(bindings));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_bind_int(bindings, 0, 32767));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_bind_string(bindings, 1, "x"));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_insert_cursor_put(insert_cursor));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_insert_cursor_flush(insert_cursor, &flushed));
    TEST_ASSERT_EQUAL_INT64(1, flushed.rows_inserted);
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_bind_int(bindings, 0, -32768));
    TEST_ASSERT_EQUAL(SQLI_OUT_OF_RANGE, sqli_insert_cursor_put(insert_cursor));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_bind_null(bindings, 0));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_bind_string(bindings, 1, "toolong"));
    TEST_ASSERT_EQUAL(SQLI_OUT_OF_RANGE, sqli_insert_cursor_put(insert_cursor));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_bind_null(bindings, 1));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_insert_cursor_put(insert_cursor));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_insert_cursor_flush(insert_cursor, &flushed));
    TEST_ASSERT_EQUAL_INT64(1, flushed.rows_inserted);
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_insert_cursor_put(insert_cursor));
    sqli_insert_cursor_destroy(insert_cursor); insert_cursor = NULL;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_query(connection,
        "SELECT COUNT(*), MAX(id) FROM sqli_review_small", &result));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_result_fetch(result));
    int64_t value; bool is_null;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_result_get_int64(result, 0, &value, &is_null));
    TEST_ASSERT_EQUAL_INT64(2, value);
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_result_get_int64(result, 1, &value, &is_null));
    TEST_ASSERT_EQUAL_INT64(32767, value);
}

static void test_repeated_statement_lifecycle(void)
{
    enum { iterations = 100 };
    execute_sql("CREATE TEMP TABLE sqli_review_lifecycle (value INTEGER)");
    struct timespec start, end;
    TEST_ASSERT_EQUAL_INT(0, clock_gettime(CLOCK_MONOTONIC, &start));
    for (int i = 0; i < iterations; ++i) {
        TEST_ASSERT_EQUAL(SQLI_OK, sqli_prepare(connection,
            "INSERT INTO sqli_review_lifecycle VALUES (1)", NULL, &statement));
        TEST_ASSERT_EQUAL(SQLI_OK, sqli_execute(statement));
        sqli_stmt_destroy(statement); statement = NULL;
    }
    TEST_ASSERT_EQUAL_INT(0, clock_gettime(CLOCK_MONOTONIC, &end));
    double elapsed_ms = (double)(end.tv_sec - start.tv_sec) * 1000.0 +
        (double)(end.tv_nsec - start.tv_nsec) / 1000000.0;
    printf("prepare/execute/destroy: %.3f ms average over %d iterations\n",
        elapsed_ms / iterations, iterations);
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_query(connection,
        "SELECT COUNT(*) FROM sqli_review_lifecycle", &result));
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_result_fetch(result));
    int64_t rows = 0;
    bool is_null = true;
    TEST_ASSERT_EQUAL(SQLI_OK, sqli_result_get_int64(result, 0, &rows, &is_null));
    TEST_ASSERT_FALSE(is_null);
    TEST_ASSERT_EQUAL_INT64(iterations, rows);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_repeated_statement_lifecycle);
    RUN_TEST(test_generated_keys_and_input_metadata);
    RUN_TEST(test_wide_rows_across_fetches);
    RUN_TEST(test_insert_cursor_partial_failure);
    RUN_TEST(test_insert_cursor_bounds_nulls_and_discard);
    return UNITY_END();
}
